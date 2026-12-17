#pragma once
// ApkCore.h - APK metadata + launcher icon extraction (x64, Windows SDK only)
#include <windows.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace apkcore {

struct ApkSignatureInfo {
    bool present = false;
    std::wstring owner;     // 所有者
    std::wstring issuer;    // 发布者
    std::wstring md5;       // 证书MD5
    std::wstring sha1;      // 证书SHA1
    std::wstring sha256;    // 证书SHA256
    std::wstring serial;    // 序列号
    std::wstring validity;  // 有效期
};

struct ApkInfo {
    std::wstring path;
    std::wstring package;
    std::wstring versionName;
    std::wstring label;       // default-locale label
    uint32_t versionCode = 0;
    uint32_t minSdk = 0;
    uint32_t targetSdk = 0;
    std::wstring iconEntry;   // path inside APK, e.g. res/mipmap-xxhdpi/ic_launcher.png
    std::vector<std::wstring> permissions;
    uint64_t fileSize = 0;
    FILETIME writeTime{};

    std::wstring launchActivity;
    std::wstring screens;     // "'small', 'normal', ..."
    std::vector<std::wstring> abis;       // lib/<abi>/ dirs
    std::vector<std::wstring> locales;    // ordered config locales, "--" for default
    std::vector<std::wstring> aaptLocales; // aapt-faithful raw locale tokens ("--_--" for default, raw bytes as-is)
    std::vector<std::pair<std::wstring, std::wstring>> labels; // locale ("" = default) -> label
    std::wstring md5;         // uppercase hex
    std::wstring buildTime;   // formatted AndroidManifest.xml DOS timestamp
    std::vector<std::wstring> nativeLibs; // basenames of lib/* and root files (for hardening detection)

    std::wstring LabelForLocale(const std::wstring& locale) const;
};

struct RasterImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;   // 32bpp, premultiplied, top-down rows
};

// Parse manifest / resources / abis / md5 / build time. Safe to call repeatedly.
bool ReadApkInfo(const std::wstring& apkPath, ApkInfo& out);

// Uppercase hex MD5 of the whole file; empty on failure.
std::wstring ComputeFileMd5(const std::wstring& apkPath,
                            void (*progress)(int pct, void* ctx) = nullptr, void* ctx = nullptr);

// Parse the v1 (JAR) signature certificate (META-INF/*.RSA|*.DSA|*.EC).
bool ReadApkSignature(const std::wstring& apkPath, ApkSignatureInfo& out);

// Extract every file entry of the APK into outDir (subdirectories created).
bool ExtractApkZip(const std::wstring& apkPath, const std::wstring& outDir, int* extractedCount = nullptr);

// Extract the launcher icon at approximately requestedSize x requestedSize.
// Returns true on success. usedEntry receives the ZIP entry actually used.
bool ExtractLauncherIcon(const std::wstring& apkPath,
                         int requestedSize,
                         RasterImage& out,
                         std::wstring* usedEntry = nullptr);

// RasterImage -> HBITMAP (32bpp top-down DIB, alpha preserved).
HBITMAP CreateBitmapFromImage(const RasterImage& img);
void DeleteBitmap(HBITMAP hb);

// RasterImage -> HICON with alpha (for IExtractIcon).
HICON CreateIconFromImage(const RasterImage& img);

// Clear the in-process icon cache.
void ClearCache();

// DPI helpers (work on Win7+ via dynamic loading).
unsigned GetWindowDpi(HWND hwnd);
float GetDpiScale(HWND hwnd);
bool EnableDpiAwarenessPerMonitorV2();

// UTF-8 -> UTF-16 helper.
std::wstring Utf8ToWide(const std::string& s);

} // namespace apkcore
