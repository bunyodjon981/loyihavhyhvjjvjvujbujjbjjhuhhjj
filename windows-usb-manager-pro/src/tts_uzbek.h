#pragma once

#include <windows.h>
#include <string>

class UzbekTtsEngine {
public:
    explicit UzbekTtsEngine(const std::wstring& cacheDir);
    ~UzbekTtsEngine();

    void Start();
    void Stop();
    void Speak(const std::wstring& text, bool withChime);

    void SetEnabled(bool enabled) { enabled_ = enabled; }
    bool IsEnabled() const { return enabled_; }

private:
    struct QueueItem {
        std::wstring text;
        bool withChime;
    };

    static DWORD WINAPI WorkerProc(LPVOID param);
    void RunLoop();
    void PlayDudChime();
    bool DownloadUzbekTtsMp3(const std::wstring& text, const std::wstring& outPath);
    bool PlayMp3Blocking(const std::wstring& path);
    void SpeakSapiFallback(const std::wstring& text);
    std::wstring BuildCachePath(const std::wstring& text) const;

    std::wstring cacheDir_;
    volatile bool enabled_;
    volatile bool stopping_;
    CRITICAL_SECTION lock_;
    HANDLE queueEvent_;
    HANDLE workerThread_;
    QueueItem* queueBuf_;
    int queueCap_;
    int queueCount_;
};
