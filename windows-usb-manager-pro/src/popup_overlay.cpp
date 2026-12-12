#include "popup_overlay.h"

static const wchar_t* POPUP_CLASS_NAME = L"USBManagerProPopupWnd";
static const UINT_PTR POPUP_TIMER_ID = 7701;

BottomRightPopup::BottomRightPopup()
    : hwnd_(nullptr), usbBitmap_(nullptr), isConnected_(true) {}

BottomRightPopup::~BottomRightPopup() {
    Dismiss();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool BottomRightPopup::Init(HINSTANCE hInst, Gdiplus::Bitmap* usbBitmap) {
    usbBitmap_ = usbBitmap;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = POPUP_CLASS_NAME;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        POPUP_CLASS_NAME,
        L"",
        WS_POPUP,
        0, 0, 350, 96,
        nullptr, nullptr, hInst, this);
    return hwnd_ != nullptr;
}

void BottomRightPopup::Show(const std::wstring& title, const std::wstring& model, bool isConnected, UINT durationMs) {
    if (!hwnd_) return;
    title_ = title;
    model_ = model;
    isConnected_ = isConnected;

    const int width = 350;
    const int height = 96;
    RECT workArea = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int x = workArea.right - width - 18;
    int y = workArea.bottom - height - 18;

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, TRUE);
    UpdateWindow(hwnd_);

    KillTimer(hwnd_, POPUP_TIMER_ID);
    SetTimer(hwnd_, POPUP_TIMER_ID, durationMs, nullptr);
}

void BottomRightPopup::Dismiss() {
    if (hwnd_) {
        KillTimer(hwnd_, POPUP_TIMER_ID);
        ShowWindow(hwnd_, SW_HIDE);
    }
}

LRESULT CALLBACK BottomRightPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    BottomRightPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<BottomRightPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<BottomRightPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    switch (msg) {
        case WM_TIMER:
            if (wParam == POPUP_TIMER_ID && self) {
                self->Dismiss();
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
            if (self) {
                self->Dismiss();
                return 0;
            }
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            if (self) {
                self->OnPaint(hwnd);
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void BottomRightPopup::OnPaint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    Gdiplus::Bitmap backBuf(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&backBuf);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, 14, 27, 51));
    g.FillRectangle(&bgBrush, 0, 0, w, h);

    Gdiplus::Color accent = isConnected_ ? Gdiplus::Color(255, 0, 229, 255) : Gdiplus::Color(255, 255, 82, 82);
    Gdiplus::Pen borderPen(accent, 3.0f);
    g.DrawRectangle(&borderPen, 1, 1, w - 3, h - 3);

    if (usbBitmap_) {
        g.DrawImage(usbBitmap_, 16, 20, 54, 54);
    }

    Gdiplus::FontFamily fontFam(L"Segoe UI");
    Gdiplus::Font titleFont(&fontFam, 12.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::Font bodyFont(&fontFam, 10.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

    Gdiplus::SolidBrush titleBrush(accent);
    Gdiplus::SolidBrush bodyBrush(Gdiplus::Color(255, 241, 245, 249));

    Gdiplus::RectF titleRect(84.0f, 16.0f, (Gdiplus::REAL)(w - 98), 24.0f);
    Gdiplus::RectF bodyRect(84.0f, 44.0f, (Gdiplus::REAL)(w - 98), 40.0f);

    Gdiplus::StringFormat sf;
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);

    g.DrawString(title_.c_str(), -1, &titleFont, titleRect, &sf, &titleBrush);
    g.DrawString(model_.c_str(), -1, &bodyFont, bodyRect, &sf, &bodyBrush);

    Gdiplus::Graphics screenG(hdc);
    screenG.DrawImage(&backBuf, 0, 0);

    EndPaint(hwnd, &ps);
}
