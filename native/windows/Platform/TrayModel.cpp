// Red-phase stub: every call does nothing. Replaced by the implementation.
#include "TrayModel.h"

namespace vitalis {

std::span<const TrayGuidEntry> TrayGuidTable()
{
    return {};
}

std::string TrayGuidKey(std::string_view, std::optional<uint8_t>)
{
    return {};
}

std::optional<GUID> TrayGuidFor(std::string_view, std::optional<uint8_t>)
{
    return std::nullopt;
}

std::wstring FormatGuid(const GUID&)
{
    return {};
}

TrayIdentityDiff DiffTrayIdentities(const std::vector<GUID>&, const std::vector<GUID>&)
{
    return {};
}

bool ShellTrayApi::Add(const GUID&, HWND, UINT, HICON, const std::wstring&)
{
    return false;
}

bool ShellTrayApi::Modify(const GUID&, std::optional<HICON>, std::optional<std::wstring>)
{
    return false;
}

void ShellTrayApi::Delete(const GUID&)
{
}

bool ShellTrayApi::SetVersion(const GUID&)
{
    return false;
}

bool ShellTrayApi::GetRect(const GUID&, RECT&)
{
    return false;
}

struct TrayModel::Entry {
    LayoutSlot slot;
};

TrayModel::TrayModel(Seams seams, HWND window, UINT callbackMessage)
    : seams_(seams), window_(window), callbackMessage_(callbackMessage)
{
}

void TrayModel::ApplyLayout(const Layout&)
{
}

void TrayModel::ApplyFrame(std::span<const VtReading>)
{
}

void TrayModel::ReAddAll()
{
}

void TrayModel::ClearCacheAndRedraw()
{
}

void TrayModel::RemoveAll()
{
}

std::optional<std::uint32_t> TrayModel::LayoutRevision() const
{
    return std::nullopt;
}

std::optional<TrayHit> TrayModel::FindSlot(POINT)
{
    return std::nullopt;
}

}  // namespace vitalis
