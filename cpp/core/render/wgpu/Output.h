#pragma once
#include "krwg.h"
#include <vector>

namespace krkrsdl3::wg
{
// Only the engine thread may use the output. Zero means no usable surface.
uint64_t Prepare(bool startup);
bool HasDisplayedSurface();
void Close();
KrOutput* Output();
uint64_t Generation();
void Queue(const KrLayer& layer);
void Failed();
int Present(uint64_t generation);
} // namespace krkrsdl3::wg
