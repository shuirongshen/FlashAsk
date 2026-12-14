#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <utility>

namespace flashask::platform {

// RAII wrapper for Win32 HANDLE (CloseHandle).
class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) noexcept : h_(h) {}
    ~UniqueHandle() { Reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : h_(std::exchange(other.h_, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            Reset();
            h_ = std::exchange(other.h_, nullptr);
        }
        return *this;
    }

    void Reset(HANDLE h = nullptr) noexcept {
        if (h_ && h_ != INVALID_HANDLE_VALUE) {
            CloseHandle(h_);
        }
        h_ = h;
    }

    HANDLE Get() const noexcept { return h_; }
    explicit operator bool() const noexcept { return h_ && h_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE h_ = nullptr;
};

// RAII wrapper for WinHTTP HINTERNET (WinHttpCloseHandle).
class UniqueInternet {
public:
    UniqueInternet() = default;
    explicit UniqueInternet(HINTERNET h) noexcept : h_(h) {}
    ~UniqueInternet() { Reset(); }

    UniqueInternet(const UniqueInternet&) = delete;
    UniqueInternet& operator=(const UniqueInternet&) = delete;

    UniqueInternet(UniqueInternet&& other) noexcept : h_(std::exchange(other.h_, nullptr)) {}
    UniqueInternet& operator=(UniqueInternet&& other) noexcept {
        if (this != &other) {
            Reset();
            h_ = std::exchange(other.h_, nullptr);
        }
        return *this;
    }

    void Reset(HINTERNET h = nullptr) noexcept {
        if (h_) {
            WinHttpCloseHandle(h_);
            h_ = nullptr;
        }
        h_ = h;
    }

    HINTERNET Get() const noexcept { return h_; }
    explicit operator bool() const noexcept { return h_ != nullptr; }

private:
    HINTERNET h_ = nullptr;
};

// RAII wrapper for GDI objects (HBITMAP, HFONT, HBRUSH, HPEN).
template <typename T>
class UniqueGdi {
public:
    UniqueGdi() = default;
    explicit UniqueGdi(T obj) noexcept : obj_(obj) {}
    ~UniqueGdi() { Reset(); }

    UniqueGdi(const UniqueGdi&) = delete;
    UniqueGdi& operator=(const UniqueGdi&) = delete;

    UniqueGdi(UniqueGdi&& other) noexcept : obj_(std::exchange(other.obj_, nullptr)) {}
    UniqueGdi& operator=(UniqueGdi&& other) noexcept {
        if (this != &other) {
            Reset();
            obj_ = std::exchange(other.obj_, nullptr);
        }
        return *this;
    }

    void Reset(T obj = nullptr) noexcept {
        if (obj_) {
            DeleteObject(obj_);
        }
        obj_ = obj;
    }

    T Get() const noexcept { return obj_; }
    explicit operator bool() const noexcept { return obj_ != nullptr; }

private:
    T obj_ = nullptr;
};

// RAII wrapper for memory HDC (DeleteDC).
class UniqueMemDC {
public:
    UniqueMemDC() = default;
    explicit UniqueMemDC(HDC dc) noexcept : dc_(dc) {}
    ~UniqueMemDC() { Reset(); }

    UniqueMemDC(const UniqueMemDC&) = delete;
    UniqueMemDC& operator=(const UniqueMemDC&) = delete;

    void Reset(HDC dc = nullptr) noexcept {
        if (dc_) DeleteDC(dc_);
        dc_ = dc;
    }

    HDC Get() const noexcept { return dc_; }
    explicit operator bool() const noexcept { return dc_ != nullptr; }

private:
    HDC dc_ = nullptr;
};

// RAII wrapper for GetDC / ReleaseDC.
class ScopedWindowDC {
public:
    explicit ScopedWindowDC(HWND hwnd) noexcept : hwnd_(hwnd), dc_(GetDC(hwnd)) {}
    ~ScopedWindowDC() {
        if (dc_) ReleaseDC(hwnd_, dc_);
    }

    ScopedWindowDC(const ScopedWindowDC&) = delete;
    ScopedWindowDC& operator=(const ScopedWindowDC&) = delete;

    HDC Get() const noexcept { return dc_; }
    explicit operator bool() const noexcept { return dc_ != nullptr; }

private:
    HWND hwnd_ = nullptr;
    HDC dc_ = nullptr;
};

// Lightweight COM smart pointer (works identically under MSVC and MinGW-w64 without ATL/WRL).
template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }

    ComPtr(const ComPtr& other) noexcept : ptr_(other.ptr_) {
        if (ptr_) ptr_->AddRef();
    }
    ComPtr& operator=(const ComPtr& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            if (ptr_) ptr_->AddRef();
        }
        return *this;
    }

    ComPtr(ComPtr&& other) noexcept : ptr_(std::exchange(other.ptr_, nullptr)) {}
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = std::exchange(other.ptr_, nullptr);
        }
        return *this;
    }

    void Reset() noexcept {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

    T* Get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    T** Put() noexcept {
        Reset();
        return &ptr_;
    }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

}  // namespace flashask::platform

#endif  // _WIN32
