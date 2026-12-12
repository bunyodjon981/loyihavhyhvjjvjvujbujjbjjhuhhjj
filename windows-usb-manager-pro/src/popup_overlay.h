#pragma once

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <string>

class BottomRightPopup {
public:
    BottomRightPopup();
    ~BottomRightPopup();

    bool Init(HINSTANCE hInst, Gdiplus::Bitmap* usbBitmap);
    void Show(const std::wstring& title, const std::wstring& model, bool isConnected, UINT durationMs = 3000);
    void Dismiss();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void OnPaint(HWND hwnd);

    HWND hwnd_;
    Gdiplus::Bitmap* usbBitmap_;
    std::wstring title_;
    std::wstring model_;
    bool isConnected_;
};
