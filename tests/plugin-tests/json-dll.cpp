#include <catch2/catch_test_macros.hpp>

#include "tjsCommHead.h"

#include "TVPStorage.h"
#include "TVPScript.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"
#include "tjsDictionary.h"

#include <filesystem>
#include <fstream>
#include <set>
#include <string>

extern tTJS *TVPScriptEngine;
extern std::set<ttstr> TVPRegisteredPlugins;

namespace {
class CurrentDirScope final {
public:
    explicit CurrentDirScope(const std::filesystem::path &dir)
    {
        TVPSetCurrentDirectory(ttstr(("file://" + dir.string() + "/").c_str()));
    }
    ~CurrentDirScope() { TVPSetCurrentDirectory(ttstr(TJS_N("file://./"))); }
};

iTJSDispatch2 *EnsureScriptsObject()
{
    if (!TVPScriptEngine)
        TVPScriptEngine = new tTJS();
    iTJSDispatch2 *global = TVPScriptEngine->GetGlobalNoAddRef();
    tTJSVariant scripts;
    if (global->PropGet(0, TJS_N("Scripts"), nullptr, &scripts, global) != TJS_S_OK)
    {
        iTJSDispatch2 *dict = TJSCreateDictionaryObject();
        tTJSVariant val(dict, dict);
        dict->Release();
        REQUIRE(global->PropSet(TJS_MEMBERENSURE, TJS_N("Scripts"), nullptr, &val, global) ==
                TJS_S_OK);
        REQUIRE(global->PropGet(0, TJS_N("Scripts"), nullptr, &scripts, global) == TJS_S_OK);
    }
    return scripts.AsObjectNoAddRef();
}

void EnsureJsonPluginLoaded()
{
    static bool indexed = false;
    if (!indexed)
    {
        krPluginTestAllRegistOnce();
        indexed = true;
    }
    ttstr moduleName(TJS_N("json.dll"));
    if (TVPRegisteredPlugins.find(moduleName) == TVPRegisteredPlugins.end())
        REQUIRE(ncbAutoRegister::LoadModule(moduleName));
}

void WriteUtf16Le(const std::filesystem::path &path, const std::u16string &text)
{
    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.good());
    const unsigned char bom[2] = {0xff, 0xfe};
    out.write(reinterpret_cast<const char *>(bom), 2);
    for (char16_t ch : text)
    {
        const unsigned char bytes[2] = {static_cast<unsigned char>(ch & 0xff),
                                        static_cast<unsigned char>(ch >> 8)};
        out.write(reinterpret_cast<const char *>(bytes), 2);
    }
    out.flush();
    REQUIRE(out.good());
}

void WriteUtf8(const std::filesystem::path &path, const std::string &text)
{
    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.good());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    REQUIRE(out.good());
}

tTJSVariant EvalJsonStorage(iTJSDispatch2 *scripts, const ttstr &filename, bool utf8)
{
    tTJSVariant method;
    REQUIRE(scripts->PropGet(0, TJS_N("evalJSONStorage"), nullptr, &method, scripts) == TJS_S_OK);
    iTJSDispatch2 *fn = method.AsObjectNoAddRef();
    REQUIRE(fn != nullptr);

    tTJSVariant name(filename);
    tTJSVariant utf8Arg(static_cast<tjs_int>(utf8 ? 1 : 0));
    tTJSVariant *args[] = {&name, &utf8Arg};
    tTJSVariant result;
    REQUIRE(fn->FuncCall(0, nullptr, nullptr, &result, 2, args, scripts) == TJS_S_OK);
    return result;
}

void RequireManifest(const tTJSVariant &result)
{
    REQUIRE(result.Type() == tvtObject);
    iTJSDispatch2 *manifest = result.AsObjectNoAddRef();
    REQUIRE(manifest != nullptr);

    tTJSVariant name;
    REQUIRE(manifest->PropGet(0, TJS_N("name"), nullptr, &name, manifest) == TJS_S_OK);
    REQUIRE(ttstr(name) == ttstr(TJS_N("银河")));

    tTJSVariant items;
    REQUIRE(manifest->PropGet(0, TJS_N("items"), nullptr, &items, manifest) == TJS_S_OK);
    iTJSDispatch2 *itemsArray = items.AsObjectNoAddRef();
    REQUIRE(itemsArray != nullptr);

    tTJSVariant first;
    REQUIRE(itemsArray->PropGetByNum(0, 0, &first, itemsArray) == TJS_S_OK);
    REQUIRE(static_cast<tjs_int>(first) == 1);
    tTJSVariant second;
    REQUIRE(itemsArray->PropGetByNum(0, 1, &second, itemsArray) == TJS_S_OK);
    REQUIRE(second.Type() == tvtInteger);
    REQUIRE(static_cast<tjs_int>(second) == 1);
    tTJSVariant third;
    REQUIRE(itemsArray->PropGetByNum(0, 2, &third, itemsArray) == TJS_S_OK);
    REQUIRE(third.Type() == tvtVoid);

    tTJSVariant nested;
    REQUIRE(manifest->PropGet(0, TJS_N("nested"), nullptr, &nested, manifest) == TJS_S_OK);
    iTJSDispatch2 *nestedObj = nested.AsObjectNoAddRef();
    REQUIRE(nestedObj != nullptr);
    tTJSVariant ok;
    REQUIRE(nestedObj->PropGet(0, TJS_N("ok"), nullptr, &ok, nestedObj) == TJS_S_OK);
    REQUIRE(static_cast<tjs_int>(ok) == 0);
}
} // namespace

TEST_CASE("json plugin parses UTF-16LE BOM Storage through Scripts.evalJSONStorage", "[json]")
{
    iTJSDispatch2 *scripts = EnsureScriptsObject();
    EnsureJsonPluginLoaded();

    const auto dir = std::filesystem::temp_directory_path() / "krkrwgpu3_json_contract";
    std::filesystem::create_directories(dir);
    const auto manifestPath = dir / "manifest.json";
    WriteUtf16Le(manifestPath,
                 u"{\"name\":\"银河\",\"items\":[1,true,null],\"nested\":{\"ok\":false}}");

    CurrentDirScope currentDir(dir);
    const tTJSVariant result = EvalJsonStorage(scripts, ttstr(TJS_N("manifest.json")), false);
    RequireManifest(result);
    std::filesystem::remove_all(dir);
}

TEST_CASE("json plugin parses UTF-8 Storage when requested", "[json]")
{
    iTJSDispatch2 *scripts = EnsureScriptsObject();
    EnsureJsonPluginLoaded();

    const auto dir = std::filesystem::temp_directory_path() / "krkrwgpu3_json_contract";
    std::filesystem::create_directories(dir);
    const auto manifestPath = dir / "manifest_utf8.json";
    WriteUtf8(manifestPath,
              "{\"name\":\"银河\",\"items\":[1,true,null],\"nested\":{\"ok\":false}}");

    CurrentDirScope currentDir(dir);
    const tTJSVariant result =
        EvalJsonStorage(scripts, ttstr(TJS_N("manifest_utf8.json")), true);
    RequireManifest(result);
    std::filesystem::remove_all(dir);
}
