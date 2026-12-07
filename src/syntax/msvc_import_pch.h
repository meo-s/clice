#pragma once

#include <vector>

namespace clang {

class CompilerInvocation;

}

struct CliceMsvcWarningState {
    unsigned spec;

    int threshold;
};

struct CliceMsvcImportState {
    void* session = nullptr;

    std::vector<CliceMsvcWarningState> warning_stack;

    bool reported = false;
};

CliceMsvcImportState* clice_msvc_import_state(clang::CompilerInvocation& invocation);
