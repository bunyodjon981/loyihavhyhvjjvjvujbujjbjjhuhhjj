#include "tts_uzbek.h"

#include <mmsystem.h>
#include <winhttp.h>
#include <ole2.h>
#include <oleauto.h>
#include <shlobj.h>
#include <cmath>
#include <cstdio>
#include <vector>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x00000800
#endif

static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "";
    std::string out(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], needed, nullptr, nullptr);
    return out;
}

static std::wstring UrlEncodeUtf8(const std::string& s) {
    static const wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring out;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((wchar_t)c);
        } else if (c == ' ') {
            out.append(L"%20");
        } else {
            out.push_back(L'%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

static unsigned long long Fnv1a64(const std::string& data) {
    unsigned long long h = 14695981039346656037ULL;
    for (unsigned char c : data) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

UzbekTtsEngine::UzbekTtsEngine(const std::wstring& cacheDir)
    : cacheDir_(cacheDir),
      enabled_(true),
      stopping_(false),
      queueEvent_(nullptr),
      workerThread_(nullptr),
      queueBuf_(nullptr),
      queueCap_(32),
      queueCount_(0) {
    InitializeCriticalSection(&lock_);
    queueBuf_ = new QueueItem[queueCap_];
    SHCreateDirectoryExW(nullptr, cacheDir_.c_str(), nullptr);
}

UzbekTtsEngine::~UzbekTtsEngine() {
    Stop();
    delete[] queueBuf_;
    DeleteCriticalSection(&lock_);
}

void UzbekTtsEngine::Start() {
    if (workerThread_) return;
    stopping_ = false;
    queueEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    workerThread_ = CreateThread(nullptr, 0, WorkerProc, this, 0, nullptr);
}

void UzbekTtsEngine::Stop() {
    stopping_ = true;
    if (queueEvent_) {
        SetEvent(queueEvent_);
    }
    if (workerThread_) {
        WaitForSingleObject(workerThread_, 2000);
        CloseHandle(workerThread_);
        workerThread_ = nullptr;
    }
    if (queueEvent_) {
        CloseHandle(queueEvent_);
        queueEvent_ = nullptr;
    }
}

void UzbekTtsEngine::Speak(const std::wstring& text, bool withChime) {
    if (!enabled_ || text.empty() || stopping_) return;
    EnterCriticalSection(&lock_);
    if (queueCount_ < queueCap_) {
        queueBuf_[queueCount_].text = text;
        queueBuf_[queueCount_].withChime = withChime;
        queueCount_++;
    }
    LeaveCriticalSection(&lock_);
    if (queueEvent_) {
        SetEvent(queueEvent_);
    }
}

DWORD WINAPI UzbekTtsEngine::WorkerProc(LPVOID param) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    static_cast<UzbekTtsEngine*>(param)->RunLoop();
    CoUninitialize();
    return 0;
}

void UzbekTtsEngine::RunLoop() {
    while (!stopping_) {
        QueueItem item;
        bool hasItem = false;

        EnterCriticalSection(&lock_);
        if (queueCount_ > 0) {
            item = queueBuf_[0];
            for (int i = 1; i < queueCount_; ++i) {
                queueBuf_[i - 1] = queueBuf_[i];
            }
            queueCount_--;
            hasItem = true;
        }
        LeaveCriticalSection(&lock_);

        if (!hasItem) {
            WaitForSingleObject(queueEvent_, 400);
            continue;
        }
        if (stopping_ || !enabled_) continue;

        if (item.withChime) {
            PlayDudChime();
        }

        std::wstring mp3Path = BuildCachePath(item.text);
        DWORD attrs = GetFileAttributesW(mp3Path.c_str());
        bool cached = (attrs != INVALID_FILE_ATTRIBUTES);

        if (!cached) {
            cached = DownloadUzbekTtsMp3(item.text, mp3Path);
        }

        bool played = false;
        if (cached) {
            played = PlayMp3Blocking(mp3Path);
        }
        if (!played) {
            SpeakSapiFallback(item.text);
        }
    }
}

void UzbekTtsEngine::PlayDudChime() {
    // Synthesize a clean 740Hz smooth "dud" sine PCM WAV in memory
    const int sampleRate = 22050;
    const int nSamples = (int)(sampleRate * 0.16);
    const int dataSize = nSamples * 2;
    std::vector<unsigned char> wav(44 + dataSize, 0);

    auto writeU32 = [&](int off, unsigned int v) {
        wav[off] = (unsigned char)(v & 0xFF);
        wav[off + 1] = (unsigned char)((v >> 8) & 0xFF);
        wav[off + 2] = (unsigned char)((v >> 16) & 0xFF);
        wav[off + 3] = (unsigned char)((v >> 24) & 0xFF);
    };
    auto writeU16 = [&](int off, unsigned short v) {
        wav[off] = (unsigned char)(v & 0xFF);
        wav[off + 1] = (unsigned char)((v >> 8) & 0xFF);
    };

    wav[0] = 'R'; wav[1] = 'I'; wav[2] = 'F'; wav[3] = 'F';
    writeU32(4, 36 + dataSize);
    wav[8] = 'W'; wav[9] = 'A'; wav[10] = 'V'; wav[11] = 'E';
    wav[12] = 'f'; wav[13] = 'm'; wav[14] = 't'; wav[15] = ' ';
    writeU32(16, 16);
    writeU16(20, 1); // PCM
    writeU16(22, 1); // Mono
    writeU32(24, sampleRate);
    writeU32(28, sampleRate * 2);
    writeU16(32, 2);
    writeU16(34, 16);
    wav[36] = 'd'; wav[37] = 'a'; wav[38] = 't'; wav[39] = 'a';
    writeU32(40, dataSize);

    const double pi = 3.14159265358979323846;
    for (int i = 0; i < nSamples; ++i) {
        double t = (double)i / (double)sampleRate;
        double env = sin(pi * ((double)i / (double)nSamples));
        short s = (short)(17000.0 * env * sin(2.0 * pi * 740.0 * t));
        writeU16(44 + i * 2, (unsigned short)s);
    }

    if (!PlaySoundW((LPCWSTR)wav.data(), nullptr, SND_MEMORY | SND_SYNC | SND_NODEFAULT)) {
        Beep(740, 150);
    }
}

std::wstring UzbekTtsEngine::BuildCachePath(const std::wstring& text) const {
    std::string utf8 = WideToUtf8(text);
    unsigned long long h = Fnv1a64(utf8);
    wchar_t hexBuf[32];
    swprintf(hexBuf, 32, L"%016llx", h);
    return cacheDir_ + L"\\uz_" + hexBuf + L".mp3";
}

bool UzbekTtsEngine::DownloadUzbekTtsMp3(const std::wstring& text, const std::wstring& outPath) {
    std::string utf8 = WideToUtf8(text);
    std::wstring encoded = UrlEncodeUtf8(utf8);
    std::wstring path = L"/translate_tts?ie=UTF-8&client=tw-ob&tl=uz&q=" + encoded;

    HINTERNET hSession = WinHttpOpen(
        L"Mozilla/5.0 (Windows NT 6.1) USBManagerPro/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return false;

    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1;
    WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    WinHttpSetTimeouts(hSession, 3000, 3000, 3000, 5000);

    bool ok = false;
    HINTERNET hConnect = WinHttpConnect(hSession, L"translate.google.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConnect) {
        HINTERNET hRequest = WinHttpOpenRequest(
            hConnect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (hRequest) {
            if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, nullptr)) {
                DWORD statusCode = 0;
                DWORD statusSize = sizeof(statusCode);
                WinHttpQueryHeaders(
                    hRequest,
                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX,
                    &statusCode,
                    &statusSize,
                    WINHTTP_NO_HEADER_INDEX);

                if (statusCode == 200) {
                    std::vector<char> allBytes;
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                        size_t oldSize = allBytes.size();
                        allBytes.resize(oldSize + avail);
                        DWORD readBytes = 0;
                        if (WinHttpReadData(hRequest, &allBytes[oldSize], avail, &readBytes)) {
                            allBytes.resize(oldSize + readBytes);
                        } else {
                            allBytes.resize(oldSize);
                            break;
                        }
                    }
                    if (allBytes.size() > 512) {
                        HANDLE hFile = CreateFileW(
                            outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                        if (hFile != INVALID_HANDLE_VALUE) {
                            DWORD written = 0;
                            if (WriteFile(hFile, allBytes.data(), (DWORD)allBytes.size(), &written, nullptr) &&
                                written == allBytes.size()) {
                                ok = true;
                            }
                            CloseHandle(hFile);
                        }
                    }
                }
            }
            WinHttpCloseHandle(hRequest);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return ok;
}

bool UzbekTtsEngine::PlayMp3Blocking(const std::wstring& path) {
    mciSendStringW(L"close usb_uz_tts", nullptr, 0, nullptr);
    std::wstring openCmd = L"open \"" + path + L"\" type mpegvideo alias usb_uz_tts";
    if (mciSendStringW(openCmd.c_str(), nullptr, 0, nullptr) != 0) {
        return false;
    }
    MCIERROR err = mciSendStringW(L"play usb_uz_tts wait", nullptr, 0, nullptr);
    mciSendStringW(L"close usb_uz_tts", nullptr, 0, nullptr);
    return err == 0;
}

void UzbekTtsEngine::SpeakSapiFallback(const std::wstring& text) {
    CLSID clsid;
    if (FAILED(CLSIDFromProgID(L"SAPI.SpVoice", &clsid))) return;
    IDispatch* pVoice = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_ALL, IID_IDispatch, (void**)&pVoice)) || !pVoice) return;

    OLECHAR methodName[] = L"Speak";
    LPOLESTR pName = methodName;
    DISPID dispid = 0;
    if (SUCCEEDED(pVoice->GetIDsOfNames(IID_NULL, &pName, 1, LOCALE_USER_DEFAULT, &dispid))) {
        VARIANT arg;
        VariantInit(&arg);
        arg.vt = VT_BSTR;
        arg.bstrVal = SysAllocString(text.c_str());
        DISPPARAMS params = { &arg, nullptr, 1, 0 };
        pVoice->Invoke(dispid, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &params, nullptr, nullptr, nullptr);
        VariantClear(&arg);
    }
    pVoice->Release();
}
