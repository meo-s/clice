module;

#ifdef WIZ_MSVC_IMPORT
#include "msvc_import_pch.h"
#include "wiz_msvc_ffi.h"

#include "clang/Lex/MicrosoftTypeLibraryImport.h"
#endif

module clice:syntax.msvc_import;

import :support.prelude;
import :vfs.file_system;
import :vfs.file_table;
import :vfs.path;

namespace clice {

#ifdef WIZ_MSVC_IMPORT
namespace {

class IdlInputs final : public llvm::vfs::ProxyFileSystem {
public:
    IdlInputs() : ProxyFileSystem(llvm::makeIntrusiveRefCnt<vfs::View>()) {}

    llvm::ErrorOr<llvm::vfs::Status> status(const llvm::Twine& path) override {
        auto result = getUnderlyingFS().status(path);
        if(!result) {
            record_missing(path, result.getError());
        } else if(result->isRegularFile()) {
            auto file = getUnderlyingFS().openFileForRead(path);
            if(file) {
                auto buffer = (*file)->getBuffer(path);
                if(buffer) {
                    record(path, vfs::content_hash((*buffer)->getBuffer()));
                }
            }
        } else if(result->isDirectory()) {
            auto key = absolute_path(path);
            if(auto found = files.find(key); found != files.end() && !found->second) {
                files.erase(found);
            }
        }
        return result;
    }

    llvm::ErrorOr<std::unique_ptr<llvm::vfs::File>>
        openFileForRead(const llvm::Twine& path) override {
        return open(path, false);
    }

    llvm::ErrorOr<std::unique_ptr<llvm::vfs::File>>
        openFileForReadBinary(const llvm::Twine& path) override {
        return open(path, true);
    }

    std::string dependencies() const {
        std::string result;
        llvm::raw_string_ostream out(result);
        for(const auto& [path, hash]: files) {
            if(hash) {
                out << *hash;
            } else {
                out << '-';
            }
            out << '\t' << path << '\n';
        }
        return result;
    }

private:
    class ObservedFile final : public llvm::vfs::File {
    public:
        ObservedFile(IdlInputs& inputs, std::string path, std::unique_ptr<llvm::vfs::File> file) :
            inputs(inputs), path(std::move(path)), file(std::move(file)) {}

        llvm::ErrorOr<llvm::vfs::Status> status() override {
            auto result = file->status();
            if(result && result->isRegularFile()) {
                // A successful __has_include can stop after open and stat.
                observe(file->getBuffer(path, -1, true, true));
            }
            return result;
        }

        llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>>
            getBuffer(const llvm::Twine& name, std::int64_t size, bool terminated, bool) override {
            auto buffer = file->getBuffer(name, size, terminated, /*IsVolatile=*/true);
            observe(buffer);
            return buffer;
        }

        llvm::ErrorOr<std::string> getName() override {
            return file->getName();
        }

        std::error_code close() override {
            return file->close();
        }

    private:
        void observe(const llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>>& buffer) {
            if(buffer) {
                inputs.record(path, vfs::content_hash((*buffer)->getBuffer()));
            }
        }

    private:
        IdlInputs& inputs;

        std::string path;

        std::unique_ptr<llvm::vfs::File> file;
    };

    llvm::ErrorOr<std::unique_ptr<llvm::vfs::File>> open(const llvm::Twine& path, bool binary) {
        auto file = binary ? getUnderlyingFS().openFileForReadBinary(path)
                           : getUnderlyingFS().openFileForRead(path);
        if(!file) {
            record_missing(path, file.getError());
            return file.getError();
        }
        return std::make_unique<ObservedFile>(*this, path.str(), std::move(*file));
    }

    llvm::SmallString<256> absolute_path(const llvm::Twine& path) const {
        llvm::SmallString<256> absolute;
        path.toVector(absolute);
        if(makeAbsolute(absolute)) {
            absolute.clear();
        } else {
            path::canonicalize(absolute);
        }
        return absolute;
    }

    void record(const llvm::Twine& path, std::optional<std::uint64_t> hash) {
        if(auto key = absolute_path(path); !key.empty()) {
            files[key] = hash;
        }
    }

    void record_missing(const llvm::Twine& path, std::error_code error) {
        // Clang stops looking for a header when its parent directory is missing.
        if(error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory) {
            record(path, std::nullopt);
        }
    }

private:
    llvm::StringMap<std::optional<std::uint64_t>> files;
};

class PrintIdl final : public clang::PreprocessorFrontendAction {
public:
    explicit PrintIdl(llvm::raw_ostream& output) : output(output) {}

private:
    void ExecuteAction() override {
        auto& instance = getCompilerInstance();
        clang::DoPrintPreprocessedInput(instance.getPreprocessor(),
                                        &output,
                                        instance.getPreprocessorOutputOpts());
    }

private:
    llvm::raw_ostream& output;
};

char* ffi_string(llvm::StringRef string) {
    auto* result = new char[string.size() + 1];
    ranges::copy(string, result);
    result[string.size()] = '\0';
    return result;
}

extern "C" void free_preprocessed_idl(char* value) {
    delete[] value;
}

extern "C" int preprocess_idl(const char* const* args,
                              size_t count,
                              char** result,
                              char** diagnostics,
                              char** dependencies) {
    auto inputs = llvm::makeIntrusiveRefCnt<IdlInputs>();
    auto invocation = std::make_shared<clang::CompilerInvocation>();
    std::string messages;
    llvm::raw_string_ostream diagnostic_stream(messages);
    clang::TextDiagnosticPrinter printer(diagnostic_stream, invocation->getDiagnosticOpts());
    clang::CompilerInstance instance(invocation);
    instance.setVirtualFileSystem(inputs);
    instance.createDiagnostics(&printer, /*ShouldOwnClient=*/false);
    instance.setVerboseOutputStream(diagnostic_stream);

    std::string output;
    bool success = clang::CompilerInvocation::CreateFromArgs(*invocation,
                                                             {args, count},
                                                             instance.getDiagnostics());
    if(success) {
        auto& directory = invocation->getFileSystemOpts().WorkingDir;
        auto error =
            directory.empty() ? std::error_code() : inputs->setCurrentWorkingDirectory(directory);
        if(error) {
            diagnostic_stream << "cannot use IDL working directory " << directory << ": "
                              << error.message() << '\n';
            success = false;
        } else {
            // This action runs inside the C++ import hook on the same thread.
            std::erase(invocation->getLangOpts().ModuleFeatures, "ms_native_cl");
            invocation->getFrontendOpts().ProgramAction = clang::frontend::PrintPreprocessedInput;
            auto& options = invocation->getPreprocessorOutputOpts();
            options = clang::PreprocessorOutputOptions();
            options.ShowCPP = true;
            llvm::raw_string_ostream output_stream(output);
            PrintIdl action(output_stream);
            success = instance.ExecuteAction(action);
        }
    }

    auto text = reinterpret_cast<const unsigned char*>(output.data());
    if(success &&
       (output.contains('\0') || !llvm::isLegalUTF8String(&text, text + output.size()))) {
        diagnostic_stream << "IDL preprocessor output is not UTF-8 text\n";
        success = false;
    }
    *result = success ? ffi_string(output) : nullptr;
    *diagnostics = messages.empty() ? nullptr : ffi_string(messages);
    *dependencies = ffi_string(inputs->dependencies());
    return success ? 0 : 1;
}

}  // namespace

class ImportWarnings final : public clang::PPCallbacks {
public:
    ImportWarnings(clang::Preprocessor& preprocessor,
                   const clang::FrontendOptions& options,
                   CliceMsvcImportState& state) : pp(preprocessor), state(state) {
        if(state.warning_stack.empty()) {
            state.warning_stack.push_back({PWS_Error, 1});
        }
        auto& active = state.warning_stack.back();
        auto flags = options.PluginArgs.find("wizmsvc");
        if(flags == options.PluginArgs.end()) {
            return;
        }
        for(llvm::StringRef flag: flags->second) {
            if(flag == "WX" || flag == "WX-") {
                warnings_as_errors = flag == "WX";
            } else if(flag == "Wall") {
                active.threshold = 4;
            } else if(flag == "w") {
                active.threshold = 0;
            } else if(flag.size() == 2 && flag[0] == 'W') {
                active.threshold = flag[1] - '0';
            } else if(flag.size() == 6 && flag.ends_with("4772")) {
                switch(flag[1]) {
                    case 'd': active.spec = PWS_Disable; break;
                    case 'e': active.spec = PWS_Error; break;
                    case 'o': active.spec = PWS_Once; break;
                    default:
                        if(flag[1] >= '1' && flag[1] <= '4') {
                            active.spec =
                                static_cast<PragmaWarningSpecifier>(PWS_Level1 + flag[1] - '1');
                        }
                }
            }
        }
    }

    void PragmaWarningPush(clang::SourceLocation, int level) override {
        state.warning_stack.push_back(state.warning_stack.back());
        if(level >= 0) {
            state.warning_stack.back().threshold = level;
        }
    }

    void PragmaWarningPop(clang::SourceLocation) override {
        if(state.warning_stack.size() > 1) {
            state.warning_stack.pop_back();
        }
    }

    void PragmaWarning(clang::SourceLocation loc,
                       PragmaWarningSpecifier spec,
                       llvm::ArrayRef<int> ids) override {
        if(!ranges::contains(ids, 4772)) {
            return;
        }
        if(spec == PWS_Suppress) {
            suppressed_at = pp.getSourceManager().getExpansionLoc(loc);
        } else {
            state.warning_stack.back().spec = spec;
        }
    }

    WizMsvcImportLevel level(clang::SourceLocation directive) const {
        auto& sources = pp.getSourceManager();
        // Clang's offsets: the pragma and the import are compared within the same Clang buffer.
        if(suppressed_at.isValid() && sources.isWrittenInSameFile(suppressed_at, directive) &&
           sources.getSpellingLineNumber(directive) ==
               sources.getSpellingLineNumber(suppressed_at) + 1) {
            return WizMsvcImportIgnored;
        }
        auto& active = state.warning_stack.back();
        if(active.spec == PWS_Error) {
            return WizMsvcImportError;
        }
        int severity = active.spec >= PWS_Level1 ? int(active.spec - PWS_Level1) + 1 : 1;
        if(active.spec == PWS_Disable || severity > active.threshold ||
           (active.spec == PWS_Once && state.reported)) {
            return WizMsvcImportIgnored;
        }
        return warnings_as_errors && !promoted ? WizMsvcImportWarningAsError : WizMsvcImportWarning;
    }

    void observe(const char* diagnostics) {
        if(diagnostics && llvm::StringRef(diagnostics).contains("C4772:")) {
            state.reported = true;
            promoted = promoted || llvm::StringRef(diagnostics).contains("error: C2220:");
        }
    }

private:
    clang::Preprocessor& pp;

    CliceMsvcImportState& state;

    clang::SourceLocation suppressed_at;

    bool warnings_as_errors = false;

    bool promoted = false;
};
#endif

class MsvcImportScope {
public:
#ifdef WIZ_MSVC_IMPORT
    MsvcImportScope(std::vector<ReportedInput>& inputs, clang::CompilerInvocation& invocation) :
        inputs(inputs), working_directory(invocation.getFileSystemOpts().WorkingDir),
        state(clice_msvc_import_state(invocation)), hook({this, generate, wiz_msvc_import_free}) {
        const auto& features = invocation.getLangOpts().ModuleFeatures;
        if(ranges::contains(features, "ms_cl_host_32")) {
            host_bits = 32;
        } else if(ranges::contains(features, "ms_cl_host_64")) {
            host_bits = 64;
        }

        const auto& plugins = invocation.getFrontendOpts().PluginArgs;
        if(auto plugin = plugins.find("wizmsvc"); plugin != plugins.end()) {
            for(llvm::StringRef flag: plugin->second) {
                if(flag.consume_front("midl=") && path::is_absolute(flag)) {
                    midl_catalog = flag.data();
                }
            }
        }
    }

    void observe(clang::CompilerInstance& instance) {
        if(!state) {
            return;
        }
        auto& pp = instance.getPreprocessor();
        auto observer = std::make_unique<ImportWarnings>(pp, instance.getFrontendOpts(), *state);
        warnings = observer.get();
        pp.addPPCallbacks(std::move(observer));
    }
#else
    MsvcImportScope(std::vector<ReportedInput>&, clang::CompilerInvocation&) {}
    void observe(clang::CompilerInstance&) {}
#endif

    MsvcImportScope(const MsvcImportScope&) = delete;

private:
#ifdef WIZ_MSVC_IMPORT
    std::vector<ReportedInput>& inputs;
    const std::string& working_directory;
    CliceMsvcImportState* state;
    ImportWarnings* warnings = nullptr;
    std::uint8_t host_bits = 0;
    const char* midl_catalog = nullptr;
    clang::MicrosoftTypeLibraryImportScope hook;

    static int generate(void* context,
                        const char* library,
                        const char* source_directory,
                        const char* target,
                        bool angled,
                        const char* const* directories,
                        size_t directory_count,
                        size_t parent_count,
                        const char* const* attributes,
                        size_t attribute_count,
                        void* name_context,
                        clang::MicrosoftTypeLibraryImport::NameQuery query_name,
                        unsigned directive_location,
                        bool prelude_ready,
                        char** result,
                        char** warnings) {
        char* dependencies = nullptr;
        auto& scope = *static_cast<MsvcImportScope*>(context);
        WizMsvcImportRequest request{
            .library = library,
            .source_dir = source_directory,
            .working_dir = scope.working_directory.c_str(),
            .target = target,
            .angled = angled,
            .directories = directories,
            .directory_count = directory_count,
            .parent_count = parent_count,
            .attributes = attributes,
            .attribute_count = attribute_count,
            .name_context = name_context,
            .query_name = query_name,
            .prelude_ready = prelude_ready,
            .missing_type_level = scope.warnings->level(
                clang::SourceLocation::getFromRawEncoding(directive_location)),
            .host_bits = scope.host_bits,
            .midl_catalog = scope.midl_catalog,
            .preprocess_idl = scope.midl_catalog ? preprocess_idl : nullptr,
            .free_preprocessed_idl = scope.midl_catalog ? free_preprocessed_idl : nullptr,
        };
        auto status =
            wiz_msvc_import(&scope.state->session, &request, result, warnings, &dependencies);
        scope.warnings->observe(*warnings);
        if(dependencies) {
            llvm::StringRef rest(dependencies);
            while(!rest.empty()) {
                auto [line, tail] = rest.split('\n');
                auto [hash, path] = line.split('\t');
                bool absent = hash == "-";
                std::uint64_t value = 0;
                if(!path.empty() && (absent || !hash.getAsInteger(10, value))) {
                    scope.inputs.emplace_back(CanonicalPath(Spelling::absolute(path)).str(),
                                              value,
                                              absent);
                }
                rest = tail;
            }
            wiz_msvc_import_free(dependencies);
        }
        return status;
    }
#endif
};

}  // namespace clice
