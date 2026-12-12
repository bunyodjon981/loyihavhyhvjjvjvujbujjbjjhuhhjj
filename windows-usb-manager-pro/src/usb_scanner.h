#pragma once

#include <windows.h>
#include <string>
#include <vector>

struct UsbDeviceInfo {
    std::wstring id;
    bool isMtpPhone;
    std::wstring model;
    std::wstring manufacturer;
    std::wstring driveLetter;   // e.g. "E:" or "MTP"
    std::wstring fileSystem;    // e.g. "FAT32", "exFAT", "NTFS", "MTP"
    std::wstring serialNumber;
    std::wstring mtpPath;       // Shell parsing path for MTP devices
    unsigned long long totalBytes;
    unsigned long long usedBytes;
    unsigned long long freeBytes;
    std::wstring subStoragesSummary;
};

struct UsbFileEntry {
    std::wstring name;
    std::wstring fullPath;
    bool isDir;
    bool isMtp;
    unsigned long long sizeBytes;
    std::wstring modifiedText;
};

std::wstring FormatGbMb(unsigned long long bytes);
std::wstring FormatShortSize(unsigned long long bytes);

std::vector<UsbDeviceInfo> ScanUsbAndMtpDevices();
std::vector<UsbFileEntry> ListDiskDirectory(const std::wstring& dirPath);
std::vector<UsbFileEntry> ListMtpDirectory(const std::wstring& mtpDevicePath, const std::vector<std::wstring>& trail);

bool CopyDiskItemToFolder(const std::wstring& srcPath, const std::wstring& destFolder);
bool CopyMtpItemToFolder(const std::wstring& mtpDevicePath, const std::vector<std::wstring>& trail,
                         const std::wstring& itemName, const std::wstring& destFolder);
