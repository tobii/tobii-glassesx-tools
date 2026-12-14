#pragma once

// What the Media Foundation encoder and decoder share. Windows only: include it only
// inside an `#if defined(_WIN32)` block.

#include <mfapi.h>
#include <windows.h>

#include <cstdio>
#include <stdexcept>
#include <string>

namespace ggo::pipeline::mf
{

/// Holds a reference for as long as it is in scope.
template <typename T>
class ComPtr
{
 public:
    ComPtr() = default;
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : pointer_{other.pointer_} { other.pointer_ = nullptr; }

    ComPtr& operator=(ComPtr&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            pointer_ = other.pointer_;
            other.pointer_ = nullptr;
        }
        return *this;
    }

    T** put()
    {
        reset();
        return &pointer_;
    }

    [[nodiscard]] T* get() const { return pointer_; }
    T* operator->() const { return pointer_; }
    explicit operator bool() const { return pointer_ != nullptr; }

    void reset()
    {
        if (pointer_ != nullptr)
        {
            pointer_->Release();
            pointer_ = nullptr;
        }
    }

 private:
    T* pointer_{nullptr};
};

/// Starts the media platform once and shuts it down when the program ends.
///
/// Started once rather than per encoder or decoder: it installs process-wide state, and
/// starting and stopping it repeatedly is a good way to find out which parts of it do
/// not expect that.
inline bool platformStarted()
{
    static const bool started{[]
                              {
                                  const HRESULT hr{MFStartup(MF_VERSION, MFSTARTUP_LITE)};
                                  return SUCCEEDED(hr);
                              }()};
    return started;
}

/// The result code as Windows documents it, for messages.
inline std::string describe(HRESULT hr)
{
    char text[16]{};
    std::snprintf(text, sizeof(text), "0x%08lx", static_cast<unsigned long>(hr));
    return text;
}

inline void requireOk(HRESULT hr, const char* what)
{
    if (FAILED(hr))
    {
        throw std::runtime_error{std::string{what} + " failed: " + describe(hr)};
    }
}

} // namespace ggo::pipeline::mf
