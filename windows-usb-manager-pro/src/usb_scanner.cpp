#include "usb_scanner.h"

#include <winioctl.h>
#include <shellapi.h>
#include <ole2.h>
#include <oleauto.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cwctype>

static std::wstring TrimWide(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) start++;
    size_t end = s.size();
    while (end > start && iswspace(s[end - 1])) end--;
    return s.substr(start, end - start);
}

static std::wstring AsciiToWide(const char* src) {
    if (!src || !*src) return L"";
    int needed = MultiByteToWideChar(CP_ACP, 0, src, -1, nullptr, 0);
    if (needed <= 1) return L"";
    std::wstring out(needed - 1, L'\0');
    MultiByteToWideChar(CP_ACP, 0, src, -1, &out[0], needed);
    return TrimWide(out);
}

static std::wstring ToLowerWide(std::wstring s) {
    for (size_t i = 0; i < s.size(); ++i) {
        s[i] = (wchar_t)towlower(s[i]);
    }
    return s;
}

std::wstring FormatGbMb(unsigned long long bytes) {
    if (bytes == 0) return L"0 MB";
    double mb = (double)bytes / (1024.0 * 1024.0);
    double gb = (double)bytes / (1024.0 * 1024.0 * 1024.0);
    wchar_t buf[96];
    if (gb >= 1.0) {
        swprintf(buf, 96, L"%.2f GB (%.0f MB)", gb, mb);
    } else {
        swprintf(buf, 96, L"%.1f MB", mb);
    }
    return buf;
}

std::wstring FormatShortSize(unsigned long long bytes) {
    wchar_t buf[64];
    if (bytes < 1024ULL) {
        swprintf(buf, 64, L"%llu B", bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        swprintf(buf, 64, L"%.1f KB", (double)bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        swprintf(buf, 64, L"%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else {
        swprintf(buf, 64, L"%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

struct StorageHwProps {
    bool isUsbBus;
    std::wstring vendor;
    std::wstring product;
    std::wstring serial;
};

static StorageHwProps QueryVolumeStorageProps(wchar_t driveChar) {
    StorageHwProps props = { false, L"", L"", L"" };
    wchar_t devPath[16];
    swprintf(devPath, 16, L"\\\\.\\%c:", driveChar);

    HANDLE hDev = CreateFileW(devPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hDev == INVALID_HANDLE_VALUE) {
        return props;
    }

    STORAGE_PROPERTY_QUERY query = {};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;

    BYTE buffer[1024] = {};
    DWORD returned = 0;
    if (DeviceIoControl(hDev, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), buffer, sizeof(buffer), &returned, nullptr)) {
        STORAGE_DEVICE_DESCRIPTOR* desc = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buffer);
        if (desc->BusType == BusTypeUsb) {
            props.isUsbBus = true;
        }
        if (desc->VendorIdOffset && desc->VendorIdOffset < returned) {
            props.vendor = AsciiToWide(reinterpret_cast<const char*>(buffer + desc->VendorIdOffset));
        }
        if (desc->ProductIdOffset && desc->ProductIdOffset < returned) {
            props.product = AsciiToWide(reinterpret_cast<const char*>(buffer + desc->ProductIdOffset));
        }
        if (desc->SerialNumberOffset && desc->SerialNumberOffset < returned) {
            props.serial = AsciiToWide(reinterpret_cast<const char*>(buffer + desc->SerialNumberOffset));
        }
    }
    CloseHandle(hDev);
    return props;
}

// --- Pure COM IDispatch helpers for Shell.Application (works identically on Win7/8/10/11) ---

static HRESULT DispatchInvoke(IDispatch* disp, LPCOLESTR name, WORD flags, VARIANT* args, int argCount, VARIANT* outRes) {
    if (!disp) return E_POINTER;
    DISPID dispid = 0;
    LPOLESTR nm = const_cast<LPOLESTR>(name);
    HRESULT hr = disp->GetIDsOfNames(IID_NULL, &nm, 1, LOCALE_USER_DEFAULT, &dispid);
    if (FAILED(hr)) return hr;

    DISPPARAMS dp = { args, nullptr, (UINT)argCount, 0 };
    if (outRes) VariantInit(outRes);
    return disp->Invoke(dispid, IID_NULL, LOCALE_USER_DEFAULT, flags, &dp, outRes, nullptr, nullptr);
}

static std::wstring GetDispStringProp(IDispatch* disp, LPCOLESTR name) {
    VARIANT res;
    if (SUCCEEDED(DispatchInvoke(disp, name, DISPATCH_PROPERTYGET, nullptr, 0, &res))) {
        std::wstring out;
        if (res.vt == VT_BSTR && res.bstrVal) out = res.bstrVal;
        VariantClear(&res);
        return out;
    }
    return L"";
}

static bool GetDispBoolProp(IDispatch* disp, LPCOLESTR name) {
    VARIANT res;
    if (SUCCEEDED(DispatchInvoke(disp, name, DISPATCH_PROPERTYGET, nullptr, 0, &res))) {
        bool b = (res.vt == VT_BOOL && res.boolVal != VARIANT_FALSE);
        VariantClear(&res);
        return b;
    }
    return false;
}

static unsigned long long VariantToU64(const VARIANT& v) {
    switch (v.vt) {
        case VT_UI8: return v.ullVal;
        case VT_I8: return v.llVal > 0 ? (unsigned long long)v.llVal : 0ULL;
        case VT_UI4: return v.ulVal;
        case VT_I4: return v.lVal > 0 ? (unsigned long long)v.lVal : 0ULL;
        case VT_R8: return v.dblVal > 0.0 ? (unsigned long long)v.dblVal : 0ULL;
        case VT_DECIMAL: {
            DOUBLE d = 0.0;
            if (SUCCEEDED(VarR8FromDec(&v.decVal, &d)) && d > 0.0) return (unsigned long long)d;
            return 0ULL;
        }
        default: return 0ULL;
    }
}

static unsigned long long GetExtendedPropU64(IDispatch* folderItem, LPCOLESTR propName) {
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_BSTR;
    arg.bstrVal = SysAllocString(propName);
    VARIANT res;
    unsigned long long out = 0;
    if (SUCCEEDED(DispatchInvoke(folderItem, L"ExtendedProperty", DISPATCH_METHOD, &arg, 1, &res))) {
        out = VariantToU64(res);
        VariantClear(&res);
    }
    VariantClear(&arg);
    return out;
}

static unsigned long long ParseSizeText(const std::wstring& txt) {
    if (txt.empty()) return 0;
    std::wstring numStr;
    std::wstring unit;
    bool inNum = false;
    for (wchar_t ch : txt) {
        if (iswdigit(ch) || ch == L'.' || ch == L',') {
            numStr.push_back(ch == L',' ? L'.' : ch);
            inNum = true;
        } else if (inNum && iswalpha(ch)) {
            unit.push_back((wchar_t)towupper(ch));
        }
    }
    if (numStr.empty()) return 0;
    double val = _wtof(numStr.c_str());
    if (val <= 0.0) return 0;
    if (unit.find(L"TB") != std::wstring::npos || unit.find(L"ТБ") != std::wstring::npos) return (unsigned long long)(val * 1024.0 * 1024.0 * 1024.0 * 1024.0);
    if (unit.find(L"GB") != std::wstring::npos || unit.find(L"ГБ") != std::wstring::npos) return (unsigned long long)(val * 1024.0 * 1024.0 * 1024.0);
    if (unit.find(L"MB") != std::wstring::npos || unit.find(L"МБ") != std::wstring::npos) return (unsigned long long)(val * 1024.0 * 1024.0);
    if (unit.find(L"KB") != std::wstring::npos || unit.find(L"КБ") != std::wstring::npos) return (unsigned long long)(val * 1024.0);
    return (unsigned long long)val;
}

static std::wstring GetDetailsOf(IDispatch* folder, IDispatch* item, int col) {
    VARIANT args[2];
    VariantInit(&args[0]);
    VariantInit(&args[1]);
    // Reverse order for IDispatch Invoke! args[1] = item, args[0] = col
    args[1].vt = VT_DISPATCH;
    args[1].pdispVal = item;
    item->AddRef();
    args[0].vt = VT_I4;
    args[0].lVal = col;
    VARIANT res;
    std::wstring out;
    if (SUCCEEDED(DispatchInvoke(folder, L"GetDetailsOf", DISPATCH_METHOD, args, 2, &res))) {
        if (res.vt == VT_BSTR && res.bstrVal) out = res.bstrVal;
        VariantClear(&res);
    }
    VariantClear(&args[0]);
    VariantClear(&args[1]);
    return out;
}

static IDispatch* OpenThisPcFolder(IDispatch** outShell) {
    *outShell = nullptr;
    CLSID clsid;
    if (FAILED(CLSIDFromProgID(L"Shell.Application", &clsid))) return nullptr;
    IDispatch* pShell = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IDispatch, (void**)&pShell)) || !pShell) {
        return nullptr;
    }
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_I4;
    arg.lVal = CSIDL_DRIVES; // 17 = Computer / This PC
    VARIANT res;
    IDispatch* pFolder = nullptr;
    if (SUCCEEDED(DispatchInvoke(pShell, L"NameSpace", DISPATCH_METHOD, &arg, 1, &res))) {
        if (res.vt == VT_DISPATCH && res.pdispVal) {
            pFolder = res.pdispVal;
            pFolder->AddRef();
        }
        VariantClear(&res);
    }
    VariantClear(&arg);
    if (!pFolder) {
        pShell->Release();
        return nullptr;
    }
    *outShell = pShell;
    return pFolder;
}

static IDispatch* GetFolderItems(IDispatch* folder, long* outCount) {
    *outCount = 0;
    VARIANT res;
    if (FAILED(DispatchInvoke(folder, L"Items", DISPATCH_METHOD, nullptr, 0, &res))) return nullptr;
    IDispatch* pItems = nullptr;
    if (res.vt == VT_DISPATCH && res.pdispVal) {
        pItems = res.pdispVal;
        pItems->AddRef();
    }
    VariantClear(&res);
    if (!pItems) return nullptr;

    VARIANT cntRes;
    if (SUCCEEDED(DispatchInvoke(pItems, L"Count", DISPATCH_PROPERTYGET, nullptr, 0, &cntRes))) {
        if (cntRes.vt == VT_I4) *outCount = cntRes.lVal;
        VariantClear(&cntRes);
    }
    return pItems;
}

static IDispatch* GetItemAt(IDispatch* items, long idx) {
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_I4;
    arg.lVal = idx;
    VARIANT res;
    IDispatch* pItem = nullptr;
    if (SUCCEEDED(DispatchInvoke(items, L"Item", DISPATCH_METHOD, &arg, 1, &res))) {
        if (res.vt == VT_DISPATCH && res.pdispVal) {
            pItem = res.pdispVal;
            pItem->AddRef();
        }
        VariantClear(&res);
    }
    VariantClear(&arg);
    return pItem;
}

static IDispatch* GetSubFolder(IDispatch* folderItem) {
    VARIANT res;
    if (FAILED(DispatchInvoke(folderItem, L"GetFolder", DISPATCH_PROPERTYGET, nullptr, 0, &res))) return nullptr;
    IDispatch* pFolder = nullptr;
    if (res.vt == VT_DISPATCH && res.pdispVal) {
        pFolder = res.pdispVal;
        pFolder->AddRef();
    }
    VariantClear(&res);
    return pFolder;
}

std::vector<UsbDeviceInfo> ScanUsbAndMtpDevices() {
    std::vector<UsbDeviceInfo> results;

    // 1. Scan logical drives for USB flash drives and USB external hard disks
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        wchar_t ch = (wchar_t)(L'A' + i);
        if (ch == L'A' || ch == L'B') continue;

        wchar_t root[4] = { ch, L':', L'\\', L'\0' };
        UINT dtype = GetDriveTypeW(root);
        if (dtype != DRIVE_REMOVABLE && dtype != DRIVE_FIXED) continue;

        StorageHwProps hw = QueryVolumeStorageProps(ch);
        if (dtype == DRIVE_FIXED && !hw.isUsbBus) {
            continue; // Skip internal HDD/SSD system partitions
        }

        wchar_t volName[MAX_PATH] = {};
        wchar_t fsName[64] = {};
        DWORD serialNum = 0;
        GetVolumeInformationW(root, volName, MAX_PATH, &serialNum, nullptr, nullptr, fsName, 64);

        ULARGE_INTEGER freeAvail = {}, totalBytes = {}, totalFree = {};
        GetDiskFreeSpaceExW(root, &freeAvail, &totalBytes, &totalFree);

        std::wstring model;
        if (!hw.vendor.empty() && !hw.product.empty()) {
            model = hw.vendor + L" " + hw.product;
        } else if (!hw.product.empty()) {
            model = hw.product;
        } else if (volName[0] != L'\0') {
            model = volName;
        } else {
            model = L"USB Xotira";
        }
        if (volName[0] != L'\0' && ToLowerWide(model).find(ToLowerWide(volName)) == std::wstring::npos) {
            model += std::wstring(L" (") + volName + L")";
        }

        wchar_t serialBuf[64];
        if (!hw.serial.empty()) {
            wcsncpy(serialBuf, hw.serial.c_str(), 63);
            serialBuf[63] = L'\0';
        } else {
            swprintf(serialBuf, 64, L"%08lX", serialNum);
        }

        UsbDeviceInfo info;
        info.isMtpPhone = false;
        info.driveLetter = std::wstring(1, ch) + L":";
        info.id = L"DISK:" + info.driveLetter + L":" + serialBuf;
        info.model = model;
        info.manufacturer = hw.vendor.empty() ? L"USB" : hw.vendor;
        info.fileSystem = fsName[0] ? fsName : L"FAT32";
        info.serialNumber = serialBuf;
        info.totalBytes = totalBytes.QuadPart;
        info.freeBytes = totalFree.QuadPart;
        info.usedBytes = (totalBytes.QuadPart >= totalFree.QuadPart) ? (totalBytes.QuadPart - totalFree.QuadPart) : 0ULL;
        results.push_back(info);
    }

    // 2. Scan MTP/WPD phones connected over USB using Windows Shell COM
    IDispatch* pShell = nullptr;
    IDispatch* pThisPc = OpenThisPcFolder(&pShell);
    if (pThisPc) {
        long count = 0;
        IDispatch* pItems = GetFolderItems(pThisPc, &count);
        if (pItems) {
            for (long i = 0; i < count; ++i) {
                IDispatch* pItem = GetItemAt(pItems, i);
                if (!pItem) continue;

                std::wstring path = GetDispStringProp(pItem, L"Path");
                std::wstring typeStr = GetDispStringProp(pItem, L"Type");
                std::wstring pathLow = ToLowerWide(path);
                std::wstring typeLow = ToLowerWide(typeStr);

                bool isPortable = (path.find(L"::{") != std::wstring::npos && pathLow.find(L"usb") != std::wstring::npos) ||
                                  (typeLow.find(L"portable") != std::wstring::npos) ||
                                  (typeLow.find(L"phone") != std::wstring::npos) ||
                                  (typeLow.find(L"переносн") != std::wstring::npos);

                if (isPortable) {
                    std::wstring phoneName = GetDispStringProp(pItem, L"Name");
                    if (phoneName.empty()) phoneName = L"Telefon (MTP)";

                    unsigned long long tot = 0, freeB = 0;
                    std::wstring subSummary;
                    IDispatch* pPhoneFolder = GetSubFolder(pItem);
                    if (pPhoneFolder) {
                        long subCnt = 0;
                        IDispatch* pSubItems = GetFolderItems(pPhoneFolder, &subCnt);
                        if (pSubItems) {
                            for (long j = 0; j < subCnt; ++j) {
                                IDispatch* pSub = GetItemAt(pSubItems, j);
                                if (!pSub) continue;
                                std::wstring sName = GetDispStringProp(pSub, L"Name");
                                unsigned long long sCap = GetExtendedPropU64(pSub, L"System.Capacity");
                                unsigned long long sFree = GetExtendedPropU64(pSub, L"System.FreeSpace");
                                if (sCap == 0) {
                                    sFree = ParseSizeText(GetDetailsOf(pPhoneFolder, pSub, 2));
                                    sCap = ParseSizeText(GetDetailsOf(pPhoneFolder, pSub, 3));
                                }
                                tot += sCap;
                                freeB += sFree;
                                if (!subSummary.empty()) subSummary += L", ";
                                subSummary += sName;
                                pSub->Release();
                            }
                            pSubItems->Release();
                        }
                        pPhoneFolder->Release();
                    }

                    UsbDeviceInfo info;
                    info.isMtpPhone = true;
                    info.id = L"MTP:" + path;
                    info.model = phoneName;
                    info.manufacturer = L"Telefon / MTP";
                    info.driveLetter = L"MTP";
                    info.fileSystem = L"MTP / WPD";
                    info.serialNumber = L"USB-MTP";
                    info.mtpPath = path;
                    info.totalBytes = tot;
                    info.freeBytes = freeB;
                    info.usedBytes = (tot >= freeB) ? (tot - freeB) : 0ULL;
                    info.subStoragesSummary = subSummary;
                    results.push_back(info);
                }
                pItem->Release();
            }
            pItems->Release();
        }
        pThisPc->Release();
    }
    if (pShell) pShell->Release();

    return results;
}

std::vector<UsbFileEntry> ListDiskDirectory(const std::wstring& dirPath) {
    std::vector<UsbFileEntry> entries;
    std::wstring searchPath = dirPath;
    if (!searchPath.empty() && searchPath.back() != L'\\') searchPath.push_back(L'\\');
    searchPath += L"*";

    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileW(searchPath.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return entries;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) continue;

        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        ULARGE_INTEGER sz;
        sz.HighPart = fd.nFileSizeHigh;
        sz.LowPart = fd.nFileSizeLow;

        FILETIME localFt;
        SYSTEMTIME st;
        wchar_t timeBuf[32] = L"";
        if (FileTimeToLocalFileTime(&fd.ftLastWriteTime, &localFt) && FileTimeToSystemTime(&localFt, &st)) {
            swprintf(timeBuf, 32, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
        }

        std::wstring full = dirPath;
        if (!full.empty() && full.back() != L'\\') full.push_back(L'\\');
        full += fd.cFileName;

        UsbFileEntry e;
        e.name = fd.cFileName;
        e.fullPath = full;
        e.isDir = isDir;
        e.isMtp = false;
        e.sizeBytes = isDir ? 0ULL : sz.QuadPart;
        e.modifiedText = timeBuf;
        entries.push_back(e);
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);

    std::sort(entries.begin(), entries.end(), [](const UsbFileEntry& a, const UsbFileEntry& b) {
        if (a.isDir != b.isDir) return a.isDir > b.isDir;
        return ToLowerWide(a.name) < ToLowerWide(b.name);
    });
    return entries;
}

static IDispatch* NavigateMtpFolder(IDispatch** outShell, const std::wstring& mtpDevicePath, const std::vector<std::wstring>& trail) {
    *outShell = nullptr;
    IDispatch* pShell = nullptr;
    IDispatch* pThisPc = OpenThisPcFolder(&pShell);
    if (!pThisPc) return nullptr;

    IDispatch* currentFolder = nullptr;
    long count = 0;
    IDispatch* pItems = GetFolderItems(pThisPc, &count);
    if (pItems) {
        for (long i = 0; i < count; ++i) {
            IDispatch* pItem = GetItemAt(pItems, i);
            if (!pItem) continue;
            if (GetDispStringProp(pItem, L"Path") == mtpDevicePath) {
                currentFolder = GetSubFolder(pItem);
                pItem->Release();
                break;
            }
            pItem->Release();
        }
        pItems->Release();
    }
    pThisPc->Release();

    if (!currentFolder) {
        if (pShell) pShell->Release();
        return nullptr;
    }

    for (const auto& seg : trail) {
        IDispatch* nextFolder = nullptr;
        long subCnt = 0;
        IDispatch* pSubItems = GetFolderItems(currentFolder, &subCnt);
        if (pSubItems) {
            for (long i = 0; i < subCnt; ++i) {
                IDispatch* pSub = GetItemAt(pSubItems, i);
                if (!pSub) continue;
                if (GetDispStringProp(pSub, L"Name") == seg) {
                    nextFolder = GetSubFolder(pSub);
                    pSub->Release();
                    break;
                }
                pSub->Release();
            }
            pSubItems->Release();
        }
        currentFolder->Release();
        currentFolder = nextFolder;
        if (!currentFolder) {
            if (pShell) pShell->Release();
            return nullptr;
        }
    }

    *outShell = pShell;
    return currentFolder;
}

std::vector<UsbFileEntry> ListMtpDirectory(const std::wstring& mtpDevicePath, const std::vector<std::wstring>& trail) {
    std::vector<UsbFileEntry> entries;
    IDispatch* pShell = nullptr;
    IDispatch* pFolder = NavigateMtpFolder(&pShell, mtpDevicePath, trail);
    if (!pFolder) return entries;

    long cnt = 0;
    IDispatch* pItems = GetFolderItems(pFolder, &cnt);
    if (pItems) {
        for (long i = 0; i < cnt; ++i) {
            IDispatch* pItem = GetItemAt(pItems, i);
            if (!pItem) continue;
            bool isDir = GetDispBoolProp(pItem, L"IsFolder");
            std::wstring name = GetDispStringProp(pItem, L"Name");
            unsigned long long sz = 0;
            if (!isDir) {
                VARIANT vSize;
                if (SUCCEEDED(DispatchInvoke(pItem, L"Size", DISPATCH_PROPERTYGET, nullptr, 0, &vSize))) {
                    sz = VariantToU64(vSize);
                    VariantClear(&vSize);
                }
                if (sz == 0) {
                    sz = ParseSizeText(GetDetailsOf(pFolder, pItem, 2));
                }
            }
            UsbFileEntry e;
            e.name = name.empty() ? L"Nomsiz" : name;
            e.fullPath = e.name;
            e.isDir = isDir;
            e.isMtp = true;
            e.sizeBytes = sz;
            e.modifiedText = L"MTP";
            entries.push_back(e);
            pItem->Release();
        }
        pItems->Release();
    }
    pFolder->Release();
    if (pShell) pShell->Release();

    std::sort(entries.begin(), entries.end(), [](const UsbFileEntry& a, const UsbFileEntry& b) {
        if (a.isDir != b.isDir) return a.isDir > b.isDir;
        return ToLowerWide(a.name) < ToLowerWide(b.name);
    });
    return entries;
}

bool CopyDiskItemToFolder(const std::wstring& srcPath, const std::wstring& destFolder) {
    SHCreateDirectoryExW(nullptr, destFolder.c_str(), nullptr);
    std::wstring fromDoubleNull = srcPath;
    fromDoubleNull.push_back(L'\0');
    fromDoubleNull.push_back(L'\0');
    std::wstring toDoubleNull = destFolder;
    toDoubleNull.push_back(L'\0');
    toDoubleNull.push_back(L'\0');

    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_COPY;
    op.pFrom = fromDoubleNull.c_str();
    op.pTo = toDoubleNull.c_str();
    op.fFlags = FOF_NOCONFIRMMKDIR;
    return SHFileOperationW(&op) == 0;
}

bool CopyMtpItemToFolder(const std::wstring& mtpDevicePath, const std::vector<std::wstring>& trail,
                         const std::wstring& itemName, const std::wstring& destFolder) {
    SHCreateDirectoryExW(nullptr, destFolder.c_str(), nullptr);
    IDispatch* pShell = nullptr;
    IDispatch* pFolder = NavigateMtpFolder(&pShell, mtpDevicePath, trail);
    if (!pFolder) return false;

    IDispatch* targetItem = nullptr;
    long cnt = 0;
    IDispatch* pItems = GetFolderItems(pFolder, &cnt);
    if (pItems) {
        for (long i = 0; i < cnt; ++i) {
            IDispatch* pItem = GetItemAt(pItems, i);
            if (!pItem) continue;
            if (GetDispStringProp(pItem, L"Name") == itemName) {
                targetItem = pItem;
                break;
            }
            pItem->Release();
        }
        pItems->Release();
    }

    bool ok = false;
    if (targetItem) {
        VARIANT destArg;
        VariantInit(&destArg);
        destArg.vt = VT_BSTR;
        destArg.bstrVal = SysAllocString(destFolder.c_str());
        VARIANT destNsRes;
        if (SUCCEEDED(DispatchInvoke(pShell, L"NameSpace", DISPATCH_METHOD, &destArg, 1, &destNsRes)) &&
            destNsRes.vt == VT_DISPATCH && destNsRes.pdispVal) {
            VARIANT copyArgs[2];
            VariantInit(&copyArgs[0]);
            VariantInit(&copyArgs[1]);
            // Reverse order for Invoke: copyArgs[1] = item, copyArgs[0] = flags (16 = Yes to All)
            copyArgs[1].vt = VT_DISPATCH;
            copyArgs[1].pdispVal = targetItem;
            targetItem->AddRef();
            copyArgs[0].vt = VT_I4;
            copyArgs[0].lVal = 16;
            if (SUCCEEDED(DispatchInvoke(destNsRes.pdispVal, L"CopyHere", DISPATCH_METHOD, copyArgs, 2, nullptr))) {
                ok = true;
            }
            VariantClear(&copyArgs[0]);
            VariantClear(&copyArgs[1]);
            VariantClear(&destNsRes);
        }
        VariantClear(&destArg);
        targetItem->Release();
    }

    pFolder->Release();
    pShell->Release();
    return ok;
}
