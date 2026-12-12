#include <windows.h>
#include <commctrl.h>
#include <dbt.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

#include "resource.h"
#include "tts_uzbek.h"
#include "usb_scanner.h"
#include "popup_overlay.h"

static const wchar_t* MAIN_WND_CLASS = L"USBManagerProMainWndClass";
static const wchar_t* APP_TITLE = L"USB Manager Pro";
static const wchar_t* RUN_REG_SUBKEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const UINT_PTR DEBOUNCE_TIMER_ID = 8801;

// GUID_DEVINTERFACE_DISK & GUID_DEVINTERFACE_WPD (explicitly defined for zero link conflicts)
static const GUID USB_GUID_DISK = { 0x53F56307, 0xB6BF, 0x11D0, { 0x94, 0xF2, 0x00, 0xA0, 0xC9, 0x1E, 0xFB, 0x8B } };
static const GUID USB_GUID_WPD  = { 0x6AC27878, 0xA6FA, 0x4155, { 0xBA, 0x85, 0xF9, 0x8F, 0x49, 0x1D, 0x4F, 0x33 } };

struct AppState {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HFONT uiFont = nullptr;
    HFONT boldFont = nullptr;
    HFONT bigFont = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH cardBrush = nullptr;
    HBRUSH inputBrush = nullptr;

    Gdiplus::Bitmap* usbPng = nullptr;
    BottomRightPopup popup;
    UzbekTtsEngine* tts = nullptr;
    NOTIFYICONDATAW nid = {};
    HDEVNOTIFY devNotifyDisk = nullptr;
    HDEVNOTIFY devNotifyWpd = nullptr;

    HWND btnRefresh = nullptr;
    HWND btnTestVoice = nullptr;
    HWND chkTts = nullptr;
    HWND chkAutoStart = nullptr;
    HWND listDevices = nullptr;
    HWND btnBack = nullptr;
    HWND editSearch = nullptr;
    HWND listFiles = nullptr;
    HWND btnOpen = nullptr;
    HWND btnExport = nullptr;

    std::vector<UsbDeviceInfo> devices;
    int selectedDevIdx = -1;
    std::wstring currentDiskPath;
    std::vector<std::wstring> currentMtpTrail;
    std::vector<UsbFileEntry> allEntries;
    std::vector<UsbFileEntry> visibleEntries;
    bool exiting = false;
};

static AppState g_app;

static std::wstring GetAppDataCacheDir() {
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
        std::wstring dir = std::wstring(path) + L"\\USBManagerPro\\tts_cache";
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        return dir;
    }
    return L".\\tts_cache";
}

static bool IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_REG_SUBKEY, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    DWORD type = 0, size = 0;
    LONG res = RegQueryValueExW(hKey, L"USBManagerPro", nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

static bool SetAutoStartEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_REG_SUBKEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) return false;
    LONG res = ERROR_SUCCESS;
    if (enable) {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring cmd = std::wstring(L"\"") + exePath + L"\" --tray";
        res = RegSetValueExW(hKey, L"USBManagerPro", 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(cmd.c_str()),
                             (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        res = RegDeleteValueW(hKey, L"USBManagerPro");
        if (res == ERROR_FILE_NOT_FOUND) res = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

static Gdiplus::Bitmap* LoadPngFromResource(HINSTANCE hInst, int resId) {
    HRSRC hRes = FindResourceW(hInst, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hRes) return nullptr;
    DWORD resSize = SizeofResource(hInst, hRes);
    HGLOBAL hMem = LoadResource(hInst, hRes);
    if (!hMem || resSize == 0) return nullptr;
    void* pData = LockResource(hMem);
    if (!pData) return nullptr;

    HGLOBAL hBuf = GlobalAlloc(GMEM_MOVEABLE, resSize);
    if (!hBuf) return nullptr;
    void* pBuf = GlobalLock(hBuf);
    memcpy(pBuf, pData, resSize);
    GlobalUnlock(hBuf);

    IStream* pStream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hBuf, TRUE, &pStream)) || !pStream) {
        GlobalFree(hBuf);
        return nullptr;
    }
    Gdiplus::Bitmap* rawBmp = Gdiplus::Bitmap::FromStream(pStream);
    Gdiplus::Bitmap* safeBmp = nullptr;
    if (rawBmp && rawBmp->GetLastStatus() == Gdiplus::Ok) {
        UINT bw = rawBmp->GetWidth();
        UINT bh = rawBmp->GetHeight();
        if (bw > 0 && bh > 0) {
            safeBmp = new Gdiplus::Bitmap((INT)bw, (INT)bh, PixelFormat32bppARGB);
            Gdiplus::Graphics g(safeBmp);
            g.DrawImage(rawBmp, 0, 0, (INT)bw, (INT)bh);
        }
    }
    delete rawBmp;
    pStream->Release();
    return safeBmp;
}

static std::wstring ToLowerStr(std::wstring s) {
    for (size_t i = 0; i < s.size(); ++i) s[i] = (wchar_t)towlower(s[i]);
    return s;
}

static void RefreshFileListView() {
    if (!g_app.listFiles) return;
    ListView_DeleteAllItems(g_app.listFiles);
    g_app.visibleEntries.clear();

    wchar_t filterBuf[256] = {};
    GetWindowTextW(g_app.editSearch, filterBuf, 256);
    std::wstring query = ToLowerStr(filterBuf);

    int rowIdx = 0;
    for (const auto& entry : g_app.allEntries) {
        if (!query.empty() && ToLowerStr(entry.name).find(query) == std::wstring::npos) continue;
        g_app.visibleEntries.push_back(entry);

        std::wstring displayName = (entry.isDir ? L"[Papka] " : L"") + entry.name;
        LVITEMW lvi = {};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = rowIdx;
        lvi.pszText = const_cast<LPWSTR>(displayName.c_str());
        ListView_InsertItem(g_app.listFiles, &lvi);

        std::wstring szText = entry.isDir ? L"Papka" : FormatShortSize(entry.sizeBytes);
        ListView_SetItemText(g_app.listFiles, rowIdx, 1, const_cast<LPWSTR>(szText.c_str()));
        ListView_SetItemText(g_app.listFiles, rowIdx, 2, const_cast<LPWSTR>(entry.modifiedText.c_str()));
        rowIdx++;
    }
}

static void LoadSelectedDeviceRoot() {
    g_app.allEntries.clear();
    if (g_app.selectedDevIdx < 0 || g_app.selectedDevIdx >= (int)g_app.devices.size()) {
        RefreshFileListView();
        return;
    }
    const UsbDeviceInfo& dev = g_app.devices[g_app.selectedDevIdx];
    if (dev.isMtpPhone) {
        g_app.currentDiskPath.clear();
        g_app.currentMtpTrail.clear();
        g_app.allEntries = ListMtpDirectory(dev.mtpPath, g_app.currentMtpTrail);
    } else {
        g_app.currentMtpTrail.clear();
        g_app.currentDiskPath = dev.driveLetter + L"\\";
        g_app.allEntries = ListDiskDirectory(g_app.currentDiskPath);
    }
    RefreshFileListView();
    InvalidateRect(g_app.hwnd, nullptr, FALSE);
}

static void UpdateWorkspaceVisibility() {
    bool hasUsb = !g_app.devices.empty();
    int showMode = hasUsb ? SW_SHOW : SW_HIDE;
    ShowWindow(g_app.listDevices, showMode);
    ShowWindow(g_app.btnBack, showMode);
    ShowWindow(g_app.editSearch, showMode);
    ShowWindow(g_app.listFiles, showMode);
    ShowWindow(g_app.btnOpen, showMode);
    ShowWindow(g_app.btnExport, showMode);

    ListView_DeleteAllItems(g_app.listDevices);
    for (int i = 0; i < (int)g_app.devices.size(); ++i) {
        const auto& dev = g_app.devices[i];
        LVITEMW lvi = {};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        lvi.pszText = const_cast<LPWSTR>(dev.model.c_str());
        ListView_InsertItem(g_app.listDevices, &lvi);

        std::wstring totTxt = dev.totalBytes > 0 ? FormatGbMb(dev.totalBytes) : L"MTP Xotira";
        ListView_SetItemText(g_app.listDevices, i, 1, const_cast<LPWSTR>(dev.driveLetter.c_str()));
        ListView_SetItemText(g_app.listDevices, i, 2, const_cast<LPWSTR>(totTxt.c_str()));
    }

    if (hasUsb) {
        if (g_app.selectedDevIdx < 0 || g_app.selectedDevIdx >= (int)g_app.devices.size()) {
            g_app.selectedDevIdx = 0;
        }
        ListView_SetItemState(g_app.listDevices, g_app.selectedDevIdx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        LoadSelectedDeviceRoot();
    } else {
        g_app.selectedDevIdx = -1;
        g_app.allEntries.clear();
        RefreshFileListView();
    }
    InvalidateRect(g_app.hwnd, nullptr, TRUE);
}

static void PerformHardwareScan(bool announceChanges, bool forceAnnounceCurrent) {
    std::vector<UsbDeviceInfo> oldDevices = g_app.devices;
    std::vector<UsbDeviceInfo> latest = ScanUsbAndMtpDevices();

    std::vector<UsbDeviceInfo> added;
    std::vector<UsbDeviceInfo> removed;

    for (const auto& dNew : latest) {
        bool found = false;
        for (const auto& dOld : oldDevices) {
            if (dOld.id == dNew.id) { found = true; break; }
        }
        if (!found) added.push_back(dNew);
    }
    for (const auto& dOld : oldDevices) {
        bool found = false;
        for (const auto& dNew : latest) {
            if (dNew.id == dOld.id) { found = true; break; }
        }
        if (!found) removed.push_back(dOld);
    }

    g_app.devices = latest;
    UpdateWorkspaceVisibility();

    if (announceChanges) {
        for (const auto& d : added) {
            g_app.popup.Show(L"USB ulandi", d.model, true, 3000);
            if (g_app.tts) g_app.tts->Speak(L"USB ulandi. Qurilma modeli: " + d.model, true);
        }
        for (const auto& d : removed) {
            g_app.popup.Show(L"USB uzildi", d.model, false, 3000);
            if (g_app.tts) g_app.tts->Speak(L"USB uzildi. Qurilma: " + d.model, true);
        }
    }

    if (forceAnnounceCurrent && added.empty() && removed.empty()) {
        if (!g_app.devices.empty()) {
            const auto& first = g_app.devices[0];
            g_app.popup.Show(L"USB ulandi", first.model, true, 3000);
            if (g_app.tts) g_app.tts->Speak(L"USB ulandi. Qurilma modeli: " + first.model, true);
        } else {
            if (g_app.tts) g_app.tts->Speak(L"USB mavjud emas, USB ulang.", false);
        }
    }
}

static std::wstring BrowseForFolder(HWND owner) {
    BROWSEINFOW bi = {};
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Faylni qayerga saqlash kerak?";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return L"";
    wchar_t path[MAX_PATH] = {};
    std::wstring out;
    if (SHGetPathFromIDListW(pidl, path)) out = path;
    CoTaskMemFree(pidl);
    return out;
}

static void ExportSelectedEntry() {
    if (g_app.selectedDevIdx < 0 || g_app.selectedDevIdx >= (int)g_app.devices.size()) return;
    int sel = ListView_GetNextItem(g_app.listFiles, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= (int)g_app.visibleEntries.size()) {
        MessageBoxW(g_app.hwnd, L"Avval ro'yxatdan fayl yoki papkani tanlang.", APP_TITLE, MB_ICONINFORMATION);
        return;
    }
    const UsbFileEntry& entry = g_app.visibleEntries[sel];
    std::wstring dest = BrowseForFolder(g_app.hwnd);
    if (dest.empty()) return;

    const UsbDeviceInfo& dev = g_app.devices[g_app.selectedDevIdx];
    bool ok = false;
    if (entry.isMtp) {
        ok = CopyMtpItemToFolder(dev.mtpPath, g_app.currentMtpTrail, entry.name, dest);
    } else {
        ok = CopyDiskItemToFolder(entry.fullPath, dest);
    }
    MessageBoxW(g_app.hwnd,
                ok ? L"Muvaffaqiyatli kompyuterga saqlandi!" : L"Nusxalashda xatolik yuz berdi.",
                APP_TITLE,
                ok ? MB_ICONINFORMATION : MB_ICONERROR);
}

static void OpenSelectedEntry() {
    if (g_app.selectedDevIdx < 0 || g_app.selectedDevIdx >= (int)g_app.devices.size()) return;
    int sel = ListView_GetNextItem(g_app.listFiles, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= (int)g_app.visibleEntries.size()) return;

    const UsbFileEntry& entry = g_app.visibleEntries[sel];
    const UsbDeviceInfo& dev = g_app.devices[g_app.selectedDevIdx];

    if (entry.isDir) {
        if (entry.isMtp) {
            g_app.currentMtpTrail.push_back(entry.name);
            g_app.allEntries = ListMtpDirectory(dev.mtpPath, g_app.currentMtpTrail);
        } else {
            g_app.currentDiskPath = entry.fullPath;
            g_app.allEntries = ListDiskDirectory(g_app.currentDiskPath);
        }
        RefreshFileListView();
        InvalidateRect(g_app.hwnd, nullptr, FALSE);
    } else {
        if (entry.isMtp) {
            ExportSelectedEntry();
        } else {
            ShellExecuteW(g_app.hwnd, L"open", entry.fullPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
}

static void NavigateUpDir() {
    if (g_app.selectedDevIdx < 0 || g_app.selectedDevIdx >= (int)g_app.devices.size()) return;
    const UsbDeviceInfo& dev = g_app.devices[g_app.selectedDevIdx];

    if (dev.isMtpPhone) {
        if (!g_app.currentMtpTrail.empty()) {
            g_app.currentMtpTrail.pop_back();
            g_app.allEntries = ListMtpDirectory(dev.mtpPath, g_app.currentMtpTrail);
            RefreshFileListView();
            InvalidateRect(g_app.hwnd, nullptr, FALSE);
        }
    } else if (!g_app.currentDiskPath.empty()) {
        std::wstring root = dev.driveLetter + L"\\";
        if (_wcsicmp(g_app.currentDiskPath.c_str(), root.c_str()) != 0) {
            size_t pos = g_app.currentDiskPath.find_last_of(L'\\');
            if (pos != std::wstring::npos) {
                std::wstring parent = g_app.currentDiskPath.substr(0, pos);
                if (parent.size() == 2 && parent[1] == L':') parent.push_back(L'\\');
                g_app.currentDiskPath = parent;
                g_app.allEntries = ListDiskDirectory(g_app.currentDiskPath);
                RefreshFileListView();
                InvalidateRect(g_app.hwnd, nullptr, FALSE);
            }
        }
    }
}

static void ShowFromTray() {
    ShowWindow(g_app.hwnd, SW_RESTORE);
    SetForegroundWindow(g_app.hwnd);
    PerformHardwareScan(false, true);
}

static void LayoutControls(int w, int h) {
    MoveWindow(g_app.chkAutoStart, w - 455, 22, 145, 26, TRUE);
    MoveWindow(g_app.chkTts, w - 300, 22, 155, 26, TRUE);
    MoveWindow(g_app.btnTestVoice, w - 135, 18, 56, 30, TRUE);
    MoveWindow(g_app.btnRefresh, w - 72, 18, 56, 30, TRUE);

    int topY = 82;
    int leftW = 350;
    int rightX = leftW + 28;
    int rightW = (w - rightX - 16) > 300 ? (w - rightX - 16) : 300;

    MoveWindow(g_app.listDevices, 16, topY, leftW, 210, TRUE);

    MoveWindow(g_app.btnBack, rightX, topY, 92, 30, TRUE);
    MoveWindow(g_app.editSearch, rightX + rightW - 200, topY + 2, 200, 26, TRUE);
    MoveWindow(g_app.listFiles, rightX, topY + 42, rightW, h - topY - 102, TRUE);
    MoveWindow(g_app.btnOpen, rightX, h - 48, 145, 34, TRUE);
    MoveWindow(g_app.btnExport, rightX + 158, h - 48, 180, 34, TRUE);
}

static void PaintMainWindow(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    Gdiplus::Bitmap back(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&back);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    Gdiplus::SolidBrush bg(Gdiplus::Color(255, 7, 17, 34));
    g.FillRectangle(&bg, 0, 0, w, h);

    // Header bar
    Gdiplus::SolidBrush card(Gdiplus::Color(255, 14, 27, 51));
    Gdiplus::Pen border(Gdiplus::Color(255, 35, 57, 99), 1.5f);
    g.FillRectangle(&card, 14, 10, w - 28, 56);
    g.DrawRectangle(&border, 14, 10, w - 28, 56);

    if (g_app.usbPng) {
        g.DrawImage(g_app.usbPng, 24, 18, 38, 38);
    }

    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font titleF(&ff, 14.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::Font subF(&ff, 9.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    Gdiplus::Font bigF(&ff, 18.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::SolidBrush whiteBr(Gdiplus::Color(255, 241, 245, 249));
    Gdiplus::SolidBrush mutedBr(Gdiplus::Color(255, 148, 163, 184));
    Gdiplus::SolidBrush cyanBr(Gdiplus::Color(255, 0, 229, 255));
    Gdiplus::SolidBrush warnBr(Gdiplus::Color(255, 255, 179, 0));
    Gdiplus::SolidBrush greenBr(Gdiplus::Color(255, 0, 230, 118));

    g.DrawString(APP_TITLE, -1, &titleF, Gdiplus::PointF(72.0f, 16.0f), &whiteBr);
    if (g_app.devices.empty()) {
        g.DrawString(L"USB mavjud emas", -1, &subF, Gdiplus::PointF(73.0f, 41.0f), &warnBr);
    } else {
        wchar_t st[64];
        swprintf(st, 64, L"%d ta USB qurilma ulangan", (int)g_app.devices.size());
        g.DrawString(st, -1, &subF, Gdiplus::PointF(73.0f, 41.0f), &greenBr);
    }

    if (g_app.devices.empty()) {
        // Empty State Card
        g.FillRectangle(&card, 16, 82, w - 32, h - 98);
        g.DrawRectangle(&border, 16, 82, w - 32, h - 98);

        if (g_app.usbPng) {
            g.DrawImage(g_app.usbPng, (w - 86) / 2, h / 2 - 125, 86, 86);
        }
        Gdiplus::StringFormat centerSf;
        centerSf.SetAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"USB mavjud emas, USB ulang", -1, &bigF,
                     Gdiplus::RectF(24.0f, (Gdiplus::REAL)(h / 2 - 22), (Gdiplus::REAL)(w - 48), 38.0f),
                     &centerSf, &warnBr);
        g.DrawString(
            L"Kompyuterga USB fleshka, tashqi disk yoki USB kabel orqali telefon ulang.\n"
            L"Ulanganda ilova o'zi 'dud' tovushi bilan o'zbek tilida modelini aytadi,\n"
            L"o'ng pastki burchakda 3 soniyali USB xabari chiqadi va barcha fayllar ko'rinadi.",
            -1, &subF,
            Gdiplus::RectF(40.0f, (Gdiplus::REAL)(h / 2 + 24), (Gdiplus::REAL)(w - 80), 90.0f),
            &centerSf, &mutedBr);
    } else if (g_app.selectedDevIdx >= 0 && g_app.selectedDevIdx < (int)g_app.devices.size()) {
        // Left bottom details card
        int cardY = 304;
        int cardH = h - cardY - 16;
        if (cardH > 120) {
            g.FillRectangle(&card, 16, cardY, 350, cardH);
            g.DrawRectangle(&border, 16, cardY, 350, cardH);

            const UsbDeviceInfo& dev = g_app.devices[g_app.selectedDevIdx];
            g.DrawString(L"QURILMA MA'LUMOTLARI", -1, &subF, Gdiplus::PointF(30.0f, (Gdiplus::REAL)(cardY + 12)), &cyanBr);
            g.DrawString(dev.model.c_str(), -1, &titleF,
                         Gdiplus::RectF(30.0f, (Gdiplus::REAL)(cardY + 34), 322.0f, 34.0f), nullptr, &whiteBr);

            std::wstring meta = L"Turi: " + dev.fileSystem + L"   •   " + dev.driveLetter +
                                L"\nSerial: " + dev.serialNumber;
            if (!dev.subStoragesSummary.empty()) {
                meta += L"\nXotiralar: " + dev.subStoragesSummary;
            }
            g.DrawString(meta.c_str(), -1, &subF,
                         Gdiplus::RectF(30.0f, (Gdiplus::REAL)(cardY + 72), 322.0f, 64.0f), nullptr, &mutedBr);

            if (dev.totalBytes > 0) {
                float pct = (float)((double)dev.usedBytes / (double)dev.totalBytes);
                if (pct < 0.0f) pct = 0.0f;
                if (pct > 1.0f) pct = 1.0f;

                int barY = cardY + 144;
                Gdiplus::SolidBrush track(Gdiplus::Color(255, 21, 37, 68));
                Gdiplus::SolidBrush fill(pct > 0.85f ? Gdiplus::Color(255, 255, 82, 82) : Gdiplus::Color(255, 0, 229, 255));
                g.FillRectangle(&track, 30, barY, 320, 10);
                g.FillRectangle(&fill, 30, barY, (int)(320.0f * pct), 10);

                std::wstring capInfo =
                    L"Jami: " + FormatGbMb(dev.totalBytes) +
                    L"\nBand: " + FormatGbMb(dev.usedBytes) +
                    L"\nBo'sh: " + FormatGbMb(dev.freeBytes);
                g.DrawString(capInfo.c_str(), -1, &subF,
                             Gdiplus::RectF(30.0f, (Gdiplus::REAL)(barY + 20), 322.0f, 70.0f), nullptr, &whiteBr);
            }
        }

        // Current path label above explorer
        const UsbDeviceInfo& dev = g_app.devices[g_app.selectedDevIdx];
        std::wstring pathLabel = dev.isMtpPhone ? dev.model : g_app.currentDiskPath;
        if (dev.isMtpPhone) {
            for (const auto& s : g_app.currentMtpTrail) pathLabel += L" / " + s;
        }
        g.DrawString(pathLabel.c_str(), -1, &subF,
                     Gdiplus::RectF(478.0f, 87.0f, (Gdiplus::REAL)(w - 700), 24.0f), nullptr, &cyanBr);
    }

    Gdiplus::Graphics screenG(hdc);
    screenG.DrawImage(&back, 0, 0);
    EndPaint(hwnd, &ps);
}

static void CreateMainControls(HWND hwnd) {
    HINSTANCE hInst = g_app.hInst;
    g_app.uiFont = CreateFontW(17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_app.boldFont = CreateFontW(17, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_app.bgBrush = CreateSolidBrush(RGB(7, 17, 34));
    g_app.cardBrush = CreateSolidBrush(RGB(14, 27, 51));
    g_app.inputBrush = CreateSolidBrush(RGB(21, 37, 68));

    auto setFont = [](HWND c, HFONT f) { SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE); };

    g_app.chkAutoStart = CreateWindowW(L"BUTTON", L"Avto-yuklash", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                       0, 0, 140, 26, hwnd, (HMENU)IDC_CHK_AUTOSTART, hInst, nullptr);
    SendMessageW(g_app.chkAutoStart, BM_SETCHECK, IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    setFont(g_app.chkAutoStart, g_app.uiFont);

    g_app.chkTts = CreateWindowW(L"BUTTON", L"O'zbekcha ovoz", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                 0, 0, 150, 26, hwnd, (HMENU)IDC_CHK_TTS, hInst, nullptr);
    SendMessageW(g_app.chkTts, BM_SETCHECK, BST_CHECKED, 0);
    setFont(g_app.chkTts, g_app.uiFont);

    g_app.btnTestVoice = CreateWindowW(L"BUTTON", L"Ovoz", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                       0, 0, 56, 30, hwnd, (HMENU)IDC_BTN_TEST_VOICE, hInst, nullptr);
    setFont(g_app.btnTestVoice, g_app.uiFont);

    g_app.btnRefresh = CreateWindowW(L"BUTTON", L"Tekshir", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                     0, 0, 56, 30, hwnd, (HMENU)IDC_BTN_REFRESH, hInst, nullptr);
    setFont(g_app.btnRefresh, g_app.boldFont);

    g_app.listDevices = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                        WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                        0, 0, 350, 210, hwnd, (HMENU)IDC_LIST_DEVICES, hInst, nullptr);
    ListView_SetExtendedListViewStyle(g_app.listDevices, LVS_EX_FULLROWSELECT);
    ListView_SetBkColor(g_app.listDevices, RGB(14, 27, 51));
    ListView_SetTextBkColor(g_app.listDevices, RGB(14, 27, 51));
    ListView_SetTextColor(g_app.listDevices, RGB(241, 245, 249));
    setFont(g_app.listDevices, g_app.uiFont);

    LVCOLUMNW col = {};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = const_cast<LPWSTR>(L"Qurilma modeli"); col.cx = 175;
    ListView_InsertColumn(g_app.listDevices, 0, &col);
    col.pszText = const_cast<LPWSTR>(L"Disk"); col.cx = 52;
    ListView_InsertColumn(g_app.listDevices, 1, &col);
    col.pszText = const_cast<LPWSTR>(L"Jami xotira"); col.cx = 115;
    ListView_InsertColumn(g_app.listDevices, 2, &col);

    g_app.btnBack = CreateWindowW(L"BUTTON", L"< Orqaga", WS_CHILD | BS_PUSHBUTTON,
                                  0, 0, 90, 30, hwnd, (HMENU)IDC_BTN_BACK, hInst, nullptr);
    setFont(g_app.btnBack, g_app.uiFont);

    g_app.editSearch = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                                       0, 0, 200, 26, hwnd, (HMENU)IDC_EDIT_SEARCH, hInst, nullptr);
    setFont(g_app.editSearch, g_app.uiFont);

    g_app.listFiles = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                      WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                      0, 0, 500, 400, hwnd, (HMENU)IDC_LIST_FILES, hInst, nullptr);
    ListView_SetExtendedListViewStyle(g_app.listFiles, LVS_EX_FULLROWSELECT);
    ListView_SetBkColor(g_app.listFiles, RGB(14, 27, 51));
    ListView_SetTextBkColor(g_app.listFiles, RGB(14, 27, 51));
    ListView_SetTextColor(g_app.listFiles, RGB(241, 245, 249));
    setFont(g_app.listFiles, g_app.uiFont);

    col.pszText = const_cast<LPWSTR>(L"Nomi"); col.cx = 320;
    ListView_InsertColumn(g_app.listFiles, 0, &col);
    col.pszText = const_cast<LPWSTR>(L"Hajmi"); col.cx = 100;
    ListView_InsertColumn(g_app.listFiles, 1, &col);
    col.pszText = const_cast<LPWSTR>(L"Sana / Turi"); col.cx = 135;
    ListView_InsertColumn(g_app.listFiles, 2, &col);

    g_app.btnOpen = CreateWindowW(L"BUTTON", L"Ochish", WS_CHILD | BS_PUSHBUTTON,
                                  0, 0, 145, 34, hwnd, (HMENU)IDC_BTN_OPEN, hInst, nullptr);
    setFont(g_app.btnOpen, g_app.boldFont);

    g_app.btnExport = CreateWindowW(L"BUTTON", L"Kompyuterga olish", WS_CHILD | BS_PUSHBUTTON,
                                    0, 0, 180, 34, hwnd, (HMENU)IDC_BTN_EXPORT, hInst, nullptr);
    setFont(g_app.btnExport, g_app.boldFont);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_app.hwnd = hwnd;
            CreateMainControls(hwnd);

            // Register device notifications for Disks & Phones (MTP/WPD)
            DEV_BROADCAST_DEVICEINTERFACE_W filterDisk = {};
            filterDisk.dbcc_size = sizeof(filterDisk);
            filterDisk.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
            filterDisk.dbcc_classguid = USB_GUID_DISK;
            g_app.devNotifyDisk = RegisterDeviceNotificationW(hwnd, &filterDisk, DEVICE_NOTIFY_WINDOW_HANDLE);

            DEV_BROADCAST_DEVICEINTERFACE_W filterWpd = {};
            filterWpd.dbcc_size = sizeof(filterWpd);
            filterWpd.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
            filterWpd.dbcc_classguid = USB_GUID_WPD;
            g_app.devNotifyWpd = RegisterDeviceNotificationW(hwnd, &filterWpd, DEVICE_NOTIFY_WINDOW_HANDLE);

            // Add System Tray Icon
            g_app.nid.cbSize = sizeof(NOTIFYICONDATAW);
            g_app.nid.hWnd = hwnd;
            g_app.nid.uID = 1;
            g_app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            g_app.nid.uCallbackMessage = WM_APP_TRAYICON;
            g_app.nid.hIcon = LoadIconW(g_app.hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
            wcsncpy(g_app.nid.szTip, APP_TITLE, 127);
            Shell_NotifyIconW(NIM_ADD, &g_app.nid);
            return 0;
        }
        case WM_SIZE: {
            RECT rc;
            GetClientRect(hwnd, &rc);
            LayoutControls(rc.right - rc.left, rc.bottom - rc.top);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, RGB(241, 245, 249));
            SetBkColor(hdc, RGB(14, 27, 51));
            return (LRESULT)g_app.cardBrush;
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, RGB(241, 245, 249));
            SetBkColor(hdc, RGB(21, 37, 68));
            return (LRESULT)g_app.inputBrush;
        }
        case WM_DEVICECHANGE: {
            if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE || wParam == DBT_DEVNODES_CHANGED) {
                KillTimer(hwnd, DEBOUNCE_TIMER_ID);
                SetTimer(hwnd, DEBOUNCE_TIMER_ID, 650, nullptr);
            }
            return TRUE;
        }
        case WM_TIMER: {
            if (wParam == DEBOUNCE_TIMER_ID) {
                KillTimer(hwnd, DEBOUNCE_TIMER_ID);
                PerformHardwareScan(true, false);
                return 0;
            }
            break;
        }
        case WM_APP_WAKE: {
            ShowFromTray();
            return 0;
        }
        case WM_APP_TRAYICON: {
            if (lParam == WM_LBUTTONDBLCLK || lParam == WM_LBUTTONUP) {
                ShowFromTray();
            } else if (lParam == WM_RBUTTONUP) {
                POINT pt;
                GetCursorPos(&pt);
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"Ochish (USB Manager Pro)");
                AppendMenuW(menu, MF_STRING, ID_TRAY_REFRESH, L"USB ni tekshirish");
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Chiqish");
                SetForegroundWindow(hwnd);
                TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_EDIT_SEARCH && code == EN_CHANGE) {
                RefreshFileListView();
            } else if (id == IDC_BTN_REFRESH || id == ID_TRAY_REFRESH) {
                PerformHardwareScan(true, true);
            } else if (id == IDC_BTN_TEST_VOICE) {
                PerformHardwareScan(false, true);
            } else if (id == IDC_CHK_TTS) {
                bool on = (SendMessageW(g_app.chkTts, BM_GETCHECK, 0, 0) == BST_CHECKED);
                if (g_app.tts) g_app.tts->SetEnabled(on);
            } else if (id == IDC_CHK_AUTOSTART) {
                bool on = (SendMessageW(g_app.chkAutoStart, BM_GETCHECK, 0, 0) == BST_CHECKED);
                SetAutoStartEnabled(on);
            } else if (id == IDC_BTN_BACK) {
                NavigateUpDir();
            } else if (id == IDC_BTN_OPEN) {
                OpenSelectedEntry();
            } else if (id == IDC_BTN_EXPORT) {
                ExportSelectedEntry();
            } else if (id == ID_TRAY_OPEN) {
                ShowFromTray();
            } else if (id == ID_TRAY_EXIT) {
                g_app.exiting = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_NOTIFY: {
            LPNMHDR nm = reinterpret_cast<LPNMHDR>(lParam);
            if (nm->idFrom == IDC_LIST_DEVICES && nm->code == LVN_ITEMCHANGED) {
                LPNMLISTVIEW pnmv = reinterpret_cast<LPNMLISTVIEW>(lParam);
                if ((pnmv->uNewState & LVIS_SELECTED) && pnmv->iItem >= 0 && pnmv->iItem < (int)g_app.devices.size()) {
                    if (g_app.selectedDevIdx != pnmv->iItem) {
                        g_app.selectedDevIdx = pnmv->iItem;
                        LoadSelectedDeviceRoot();
                    }
                }
            } else if (nm->idFrom == IDC_LIST_FILES && nm->code == NM_DBLCLK) {
                OpenSelectedEntry();
            }
            return 0;
        }
        case WM_CLOSE: {
            if (!g_app.exiting) {
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            }
            break;
        }
        case WM_ENDSESSION: {
            if (wParam) {
                g_app.exiting = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PaintMainWindow(hwnd);
            return 0;
        }
        case WM_DESTROY: {
            Shell_NotifyIconW(NIM_DELETE, &g_app.nid);
            if (g_app.devNotifyDisk) UnregisterDeviceNotification(g_app.devNotifyDisk);
            if (g_app.devNotifyWpd) UnregisterDeviceNotification(g_app.devNotifyWpd);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    bool startInTray = (lpCmdLine && wcsstr(lpCmdLine, L"--tray") != nullptr);

    HANDLE hMutex = CreateMutexW(nullptr, FALSE, L"Local\\USBManagerPro_SingleInstance_Mutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!startInTray) {
            HWND existing = FindWindowW(MAIN_WND_CLASS, nullptr);
            if (existing) {
                PostMessageW(existing, WM_APP_WAKE, 0, 0);
            }
        }
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr);

    // Enable auto-start automatically on first run
    if (!IsAutoStartEnabled()) {
        SetAutoStartEnabled(true);
    }

    g_app.hInst = hInstance;
    g_app.usbPng = LoadPngFromResource(hInstance, IDB_USB_PNG);
    g_app.popup.Init(hInstance, g_app.usbPng);
    g_app.tts = new UzbekTtsEngine(GetAppDataCacheDir());
    g_app.tts->Start();

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = MAIN_WND_CLASS;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0,
        MAIN_WND_CLASS,
        APP_TITLE,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1020, 660,
        nullptr, nullptr, hInstance, nullptr);

    PerformHardwareScan(false, !startInTray);
    if (!startInTray) {
        ShowWindow(hwnd, SW_SHOWNORMAL);
        UpdateWindow(hwnd);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.tts->Stop();
    delete g_app.tts;
    g_app.tts = nullptr;
    delete g_app.usbPng;
    g_app.usbPng = nullptr;
    if (g_app.uiFont) DeleteObject(g_app.uiFont);
    if (g_app.boldFont) DeleteObject(g_app.boldFont);
    if (g_app.bgBrush) DeleteObject(g_app.bgBrush);
    if (g_app.cardBrush) DeleteObject(g_app.cardBrush);
    if (g_app.inputBrush) DeleteObject(g_app.inputBrush);

    Gdiplus::GdiplusShutdown(gdiToken);
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return 0;
}
