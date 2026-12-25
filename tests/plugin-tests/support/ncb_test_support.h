// Process-wide test harness helpers shared by the ported plugin test suites.
#pragma once

// ncbAutoRegister::AllRegist() is append-only in this port (repeated calls
// duplicate every indexed registrar). The reference CMake builds one process
// per suite; this combined host test binary shares one process, so index the
// built-in NCB modules exactly once.
void krPluginTestAllRegistOnce();

// Ensures TVPInitScriptEngine() has run (even if an earlier test created a bare
// new tTJS() without registering Scripts/Storages/Window/Layer/WaveSoundBuffer),
// resets the NCB loaded-module set when the script engine instance changes, and
// indexes built-in NCB modules once.
void krPluginTestEnsureFullEngine();
