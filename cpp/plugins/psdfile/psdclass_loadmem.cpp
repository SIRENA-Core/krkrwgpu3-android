// 原版 Windows 専用のオンメモリロード実装 (LOAD_MEMORY マクロ, GlobalAlloc /
// IStream 使用) は本プロジェクト(Android/macOS)では無効化している。
// PSD の読み込みは psdclass_loadstream.cpp /
// psdclass_loadstreambase.cpp の tTJSBinaryStream 経路のみを使用する。
