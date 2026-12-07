module;

#ifdef WIZ_MSVC_IMPORT
#include "msvc_import_pch.h"
#include "wiz_msvc_ffi.h"

#include "clang/Lex/MicrosoftTypeLibraryImport.h"
#endif

module clice:syntax.msvc_import;

import :support.prelude;
import :vfs.file_table;
import :vfs.path;

namespace clice {

#ifdef WIZ_MSVC_IMPORT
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
