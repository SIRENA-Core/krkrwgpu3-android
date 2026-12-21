#include "tjsCommHead.h"
#include "LayerAccessibility.h"

#include "DrawDevice.h"
#include "LayerManager.h"
#include "WindowIntf.h"
#include "tjsNativeLayer.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace
{
constexpr size_t kMaxNodes = 4096;
constexpr int kMaxDepth = 64;

void AppendJsonString(std::string& out, const std::string& value)
{
    static const char hex[] = "0123456789abcdef";
    out.push_back('"');
    for (unsigned char c : value)
    {
        switch (c)
        {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20)
                {
                    out += "\\u00";
                    out.push_back(hex[c >> 4]);
                    out.push_back(hex[c & 0x0f]);
                }
                else
                {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

struct Node
{
    tTJSNI_BaseLayer* layer = nullptr;
    std::string id;
    std::string parent;
    std::vector<std::string> children;
};

void Collect(tTJSNI_BaseLayer* layer,
             const std::string& parent,
             const std::unordered_set<tTJSNI_BaseLayer*>& live,
             std::unordered_set<tTJSNI_BaseLayer*>& seen,
             std::vector<Node>& nodes,
             int depth)
{
    if (!layer || live.count(layer) == 0 || seen.count(layer) != 0 ||
        depth > kMaxDepth || nodes.size() >= kMaxNodes)
        return;
    seen.insert(layer);

    Node node;
    node.layer = layer;
    node.id = "n" + std::to_string(nodes.size() + 1);
    node.parent = parent;
    const std::string id = node.id;
    nodes.push_back(std::move(node));
    const size_t parentIndex = nodes.size() - 1;

    std::vector<tTJSNI_BaseLayer*> children;
    const tjs_uint count = layer->GetCount();
    if (count > kMaxNodes)
        return;
    for (tjs_uint i = 0; i < count && nodes.size() < kMaxNodes; ++i)
    {
        tTJSNI_BaseLayer* child = layer->GetChildren(static_cast<tjs_int>(i));
        if (child && live.count(child) != 0 && seen.count(child) == 0)
            children.push_back(child);
    }
    for (tTJSNI_BaseLayer* child : children)
    {
        if (nodes.size() >= kMaxNodes)
            break;
        const size_t before = nodes.size();
        Collect(child, id, live, seen, nodes, depth + 1);
        if (nodes.size() > before)
            nodes[parentIndex].children.push_back(nodes[before].id);
    }
}

tTVPLayerManager* ActiveLayerManager()
{
    auto fromWindow = [](tTJSNI_Window* window) -> tTVPLayerManager*
    {
        if (!window || !window->GetDrawDevice())
            return nullptr;
        tTJSNI_BaseLayer* primary = window->GetDrawDevice()->GetPrimaryLayer();
        return primary ? primary->GetManager() : nullptr;
    };
    if (tTVPLayerManager* manager = fromWindow(TVPMainWindow))
        return manager;
    const tjs_int count = TVPGetWindowCount();
    for (tjs_int i = count - 1; i >= 0; --i)
    {
        if (tTVPLayerManager* manager = fromWindow(TVPGetWindowListAt(i)))
            return manager;
    }
    return nullptr;
}
} // namespace

std::string TVPBuildLayerAccessibilityJson(tTVPLayerManager* manager)
{
    static const char empty[] = "{\"root\":null,\"nodes\":[]}";
    if (!manager)
        return empty;
    tTJSNI_BaseLayer* primary = manager->GetPrimaryLayer();
    if (!primary)
        return empty;

    std::unordered_set<tTJSNI_BaseLayer*> live;
    for (tTJSNI_BaseLayer* layer : manager->GetAllNodes())
    {
        if (layer)
            live.insert(layer);
    }
    live.insert(primary);

    std::vector<Node> nodes;
    std::unordered_set<tTJSNI_BaseLayer*> seen;
    Collect(primary, std::string(), live, seen, nodes, 0);
    if (nodes.empty())
        return empty;

    std::string out = "{\"root\":";
    AppendJsonString(out, nodes.front().id);
    out += ",\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i)
    {
        if (i)
            out.push_back(',');
        const Node& node = nodes[i];
        tTJSNI_BaseLayer* layer = node.layer;
        const bool hasImage = layer->GetHasImage();
        const char* role = i == 0 ? "window" : hasImage ? "image" : "container";
        const std::string name = layer->GetName().AsStdString();

        out += "{\"id\":";
        AppendJsonString(out, node.id);
        out += ",\"parent\":";
        if (node.parent.empty())
            out += "null";
        else
            AppendJsonString(out, node.parent);
        out += ",\"children\":[";
        for (size_t j = 0; j < node.children.size(); ++j)
        {
            if (j)
                out.push_back(',');
            AppendJsonString(out, node.children[j]);
        }
        out += "],\"role\":";
        AppendJsonString(out, role);
        out += ",\"label\":";
        AppendJsonString(out, name);
        out += ",\"name\":";
        AppendJsonString(out, name);
        out += ",\"bounds\":{\"x\":" + std::to_string(layer->GetLeft()) +
               ",\"y\":" + std::to_string(layer->GetTop()) +
               ",\"width\":" + std::to_string(layer->GetWidth()) +
               ",\"height\":" + std::to_string(layer->GetHeight()) + "}";
        out += ",\"visible\":";
        out += layer->GetVisible() ? "true" : "false";
        out += ",\"opacity\":" + std::to_string(layer->GetOpacity());
        out += ",\"hasImage\":";
        out += hasImage ? "true" : "false";
        out += ",\"enabled\":";
        out += layer->GetEnabled() ? "true" : "false";
        out.push_back('}');
    }
    out += "]}";
    return out;
}

extern "C" size_t krkrwgpu3_layer_accessibility_json(char* buffer, size_t capacity)
{
    try
    {
        const std::string json = TVPBuildLayerAccessibilityJson(ActiveLayerManager());
        const size_t required = json.size() + 1;
        if (buffer && capacity)
        {
            const size_t copy = std::min(json.size(), capacity - 1);
            if (copy)
                std::memcpy(buffer, json.data(), copy);
            buffer[copy] = '\0';
        }
        return required;
    }
    catch (...)
    {
        if (buffer && capacity)
            buffer[0] = '\0';
        return 0;
    }
}
