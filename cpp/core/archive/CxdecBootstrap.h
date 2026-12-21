#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "CxdecRuntime.h"

// Process-wide access to the Hxv4 bootstrap scheme for the current project
// directory. Used by the TJS System/Storages compatibility hooks and by the
// startup-script override in TVPScript.cpp.
namespace CxdecBootstrap
{
KrCxdecScheme* ProjectScheme();
bool GetStartupTjs(const uint8_t** data, size_t* len);
bool HashPath(const std::string& name, uint8_t outHash[8]);
bool HashFile(const std::string& name, uint8_t outHash[32]);
void Reset();
} // namespace CxdecBootstrap
