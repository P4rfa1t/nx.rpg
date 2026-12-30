#pragma once
#include <JavaScriptCore/JavaScript.h>

// Installs an interpreter-only, intentionally partial WebAssembly implementation.
// Call only on the JS context's owning thread, before loading scripts. Explicitly
// replaces native WebAssembly; contexts where this is not called remain unchanged.
// Returns false and sets exception on failure.
bool nxrpg_install_wasm3(JSGlobalContextRef context, JSValueRef* exception);
