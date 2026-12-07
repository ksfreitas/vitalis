#include "PlaceholderPanelContent.h"

#include "PanelCommon.h"
#include "Platform/Tokens.h"
#include "StringIds.h"

#include <windows.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace vitalis {
namespace {

using Microsoft::WRL::ComPtr;

// Inner padding of the content: space-3 (12 px), as the design's card padding.
constexpr float kPadding = static_cast<float>(tokens::kSpace3);
// Gap between the module name and the hero value: space-1 (4 px).
constexpr float kGap = static_cast<float>(tokens::kSpace1);

// String-table id of a module name, by module code. Zero for a code the table does not know.
unsigned ModuleNameId(const std::string& module)
{
    struct Pair {
        std::string_view code;
        unsigned id;
    };
    static constexpr Pair kPairs[] = {
        {"cpu", strings::IDS_MODULE_CPU_NAME},
        {"gpu", strings::IDS_MODULE_GPU_NAME},
        {"mem", strings::IDS_MODULE_MEM_NAME},
        {"disk", strings::IDS_MODULE_DISK_NAME},
        {"net", strings::IDS_MODULE_NET_NAME},
        {"tmp", strings::IDS_MODULE_TMP_NAME},
    };
    for (const Pair& pair : kPairs) {
        if (pair.code == module) {
            return pair.id;
        }
    }
    return 0;
}

// A text format of one size and weight, in DIPs. Null when DirectWrite fails.
ComPtr<IDWriteTextFormat> MakeFormat(IDWriteFactory* dwrite, int size, int weight)
{
    ComPtr<IDWriteTextFormat> format;
    if (dwrite == nullptr ||
        FAILED(dwrite->CreateTextFormat(panel::kSansFamily, nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        static_cast<float>(size), panel::kStyleLocale, format.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    return format;
}

}  // namespace

PlaceholderPanelContent::PlaceholderPanelContent()
    : language_(SystemLanguage())
{
}

float PlaceholderPanelContent::Measure(float, ID2D1RenderTarget*, IDWriteFactory* dwrite)
{
    dwrite_ = dwrite;
    // Padding, the module name line, the gap and the hero line. The text is not wrapped, so the width is not needed.
    return 2.0f * kPadding + static_cast<float>(tokens::kTitleLineHeight) + kGap +
           static_cast<float>(tokens::kMetricHeroLineHeight);
}

void PlaceholderPanelContent::Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme)
{
    if (rt == nullptr) {
        return;
    }
    ComPtr<ID2D1SolidColorBrush> ink;
    if (FAILED(rt->CreateSolidColorBrush(panel::ToColor(theme.kInk), ink.ReleaseAndGetAddressOf()))) {
        return;
    }

    // The module name: the table text of the module, or the code when the table has no entry.
    std::wstring name = LoadStringForLanguage(ModuleNameId(module_), language_);
    if (name.empty()) {
        name = panel::Utf16(module_);
    }
    const ComPtr<IDWriteTextFormat> titleFormat =
        MakeFormat(dwrite_, tokens::kTitleFontSize, tokens::kTitleFontWeight);
    const D2D1_RECT_F titleRect = D2D1::RectF(rectDip.left + kPadding, rectDip.top + kPadding, rectDip.right - kPadding,
                                              rectDip.top + kPadding + static_cast<float>(tokens::kTitleLineHeight));
    if (titleFormat && !name.empty()) {
        rt->DrawTextW(name.c_str(), static_cast<UINT32>(name.size()), titleFormat.Get(), titleRect, ink.Get());
    }

    // The hero value, from vt_panel_details. Nothing is drawn until the first details arrive.
    if (!data_) {
        return;
    }
    const std::wstring hero = panel::Utf16(data_->hero.text);
    const ComPtr<IDWriteTextFormat> heroFormat =
        MakeFormat(dwrite_, tokens::kMetricHeroFontSize, tokens::kMetricHeroFontWeight);
    const float heroTop = titleRect.bottom + kGap;
    const D2D1_RECT_F heroRect = D2D1::RectF(rectDip.left + kPadding, heroTop, rectDip.right - kPadding,
                                             heroTop + static_cast<float>(tokens::kMetricHeroLineHeight));
    if (heroFormat && !hero.empty()) {
        rt->DrawTextW(hero.c_str(), static_cast<UINT32>(hero.size()), heroFormat.Get(), heroRect, ink.Get());
    }
}

}  // namespace vitalis
