#pragma once
#include <windows.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace piano::winui {
namespace xaml = winrt::Microsoft::UI::Xaml;

void start(const wchar_t *&stage);
void attach(xaml::Hosting::DesktopWindowXamlSource &island, HWND host, const xaml::UIElement &content);
void resize(const xaml::Hosting::DesktopWindowXamlSource &island, HWND host);
xaml::Style style(const wchar_t *key);
xaml::Media::Brush brush(const wchar_t *key);
}
