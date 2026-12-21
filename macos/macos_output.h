#pragma once
#include <cstdint>
#include <vector>

namespace krkrwgpu3::mac
{
void SetOutputView(void* nsview, int width, int height);
void ResizeOutput(int width, int height);
void ClearOutputView();
bool CaptureOutputFrame(std::vector<uint8_t>& rgba, int& width, int& height);
} // namespace krkrwgpu3::mac
