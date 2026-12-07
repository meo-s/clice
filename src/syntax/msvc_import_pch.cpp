#ifdef WIZ_MSVC_IMPORT
#include "msvc_import_pch.h"

#include "wiz_msvc_ffi.h"

#include "llvm/Bitstream/BitstreamWriter.h"
#include "clang/Frontend/CompilerInvocation.h"
#include "clang/Lex/PPCallbacks.h"
#include "clang/Serialization/ASTReader.h"
#include "clang/Serialization/ModuleFileExtension.h"

namespace {

class ImportExtension final :
    public llvm::RTTIExtends<ImportExtension, clang::ModuleFileExtension> {
public:
    inline static char ID;
    CliceMsvcImportState state;

    ~ImportExtension() override {
        wiz_msvc_import_free_session(state.session);
    }

    clang::ModuleFileExtensionMetadata getExtensionMetadata() const override {
        return {"wiz.msvc.import", WIZ_MSVC_IMPORT_SESSION_VERSION, 0, {}};
    }

    class Writer final : public clang::ModuleFileExtensionWriter {
    public:
        explicit Writer(ImportExtension* owner) : ModuleFileExtensionWriter(owner) {}

        void writeExtensionContents(clang::Sema&, llvm::BitstreamWriter& stream) override {
            auto* owner = static_cast<ImportExtension*>(getExtension());
            auto& state = owner->state;
            if(!state.warning_stack.empty()) {
                llvm::SmallVector<std::uint64_t> words{std::uint64_t(state.reported)};
                for(auto& frame: state.warning_stack) {
                    words.push_back(frame.spec);
                    words.push_back(frame.threshold);
                }
                stream.EmitRecord(clang::serialization::FIRST_EXTENSION_RECORD_ID + 1, words);
            }
            auto* bindings = wiz_msvc_import_save_session(state.session);
            if(!bindings) {
                return;
            }
            auto layout = std::make_shared<llvm::BitCodeAbbrev>();
            layout->Add(llvm::BitCodeAbbrevOp(clang::serialization::FIRST_EXTENSION_RECORD_ID));
            layout->Add(llvm::BitCodeAbbrevOp(llvm::BitCodeAbbrevOp::Blob));
            auto abbrev = stream.EmitAbbrev(std::move(layout));
            std::uint64_t record[] = {clang::serialization::FIRST_EXTENSION_RECORD_ID};
            stream.EmitRecordWithBlob(abbrev, record, llvm::StringRef(bindings));
            wiz_msvc_import_free(bindings);
        }
    };

    std::unique_ptr<clang::ModuleFileExtensionWriter>
        createExtensionWriter(clang::ASTWriter&) override {
        return std::make_unique<Writer>(this);
    }

    std::unique_ptr<clang::ModuleFileExtensionReader>
        createExtensionReader(const clang::ModuleFileExtensionMetadata& metadata,
                              clang::ASTReader& reader,
                              clang::serialization::ModuleFile& file,
                              const llvm::BitstreamCursor& contents) override {
        if(file.Kind == clang::serialization::MK_PCH ||
           file.Kind == clang::serialization::MK_Preamble) {
            if(metadata.MajorVersion != WIZ_MSVC_IMPORT_SESSION_VERSION || !restore(contents)) {
                auto& diagnostics = reader.getDiags();
                diagnostics.Report(diagnostics.getCustomDiagID(
                    clang::DiagnosticsEngine::Error,
                    "invalid type library import state in precompiled header"));
            }
        }
        return {};
    }

private:
    bool restore(llvm::BitstreamCursor stream) {
        while(true) {
            auto entry = stream.advanceSkippingSubblocks();
            if(!entry) {
                llvm::consumeError(entry.takeError());
                return false;
            }
            if(entry->Kind == llvm::BitstreamEntry::EndBlock) {
                return true;
            }
            if(entry->Kind != llvm::BitstreamEntry::Record || !restore_record(stream, entry->ID)) {
                return false;
            }
        }
    }

    bool restore_record(llvm::BitstreamCursor& stream, unsigned id) {
        llvm::SmallVector<std::uint64_t> fields;
        llvm::StringRef payload;
        auto code = stream.readRecord(id, fields, &payload);
        if(!code) {
            llvm::consumeError(code.takeError());
            return false;
        }
        if(*code == clang::serialization::FIRST_EXTENSION_RECORD_ID) {
            return !payload.contains('\0') &&
                   wiz_msvc_import_restore_session(&state.session, payload.str().c_str());
        }
        if(*code != clang::serialization::FIRST_EXTENSION_RECORD_ID + 1 || fields.size() < 3 ||
           fields.size() % 2 != 1 || fields.front() > 1) {
            return false;
        }
        state.warning_stack.clear();
        state.reported = fields.front();
        for(std::size_t i = 1; i < fields.size(); i += 2) {
            if(fields[i] > clang::PPCallbacks::PWS_Level4 || fields[i + 1] > 4) {
                return false;
            }
            state.warning_stack.push_back(
                {static_cast<unsigned>(fields[i]), static_cast<int>(fields[i + 1])});
        }
        return true;
    }
};

}  // namespace

CliceMsvcImportState* clice_msvc_import_state(clang::CompilerInvocation& invocation) {
    if(!invocation.getLangOpts().hasMicrosoftComponentFeature("ms_native_cl")) {
        return nullptr;
    }
    auto extension = std::make_shared<ImportExtension>();
    invocation.getFrontendOpts().ModuleFileExtensions.push_back(extension);
    return &extension->state;
}
#endif
