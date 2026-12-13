#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mferror.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

// TopLiveCam's own in-process media source. Do not reuse Microsoft's sample CLSID.
// {A6C6A0D7-28AE-4D7B-A19F-74B0A3E4C001}
constexpr GUID CLSID_TOPLIVECAM_MEDIA_SOURCE = {
    0xa6c6a0d7, 0x28ae, 0x4d7b, {0xa1, 0x9f, 0x74, 0xb0, 0xa3, 0xe4, 0xc0, 0x01}};
constexpr wchar_t TOPLIVECAM_CLSID_TEXT[] = L"{A6C6A0D7-28AE-4D7B-A19F-74B0A3E4C001}";
constexpr wchar_t TOPLIVECAM_PIPE[] = L"\\\\.\\pipe\\TopLiveCam.Frame.v1";
constexpr UINT32 CAMERA_WIDTH = 1280;
constexpr UINT32 CAMERA_HEIGHT = 720;
constexpr UINT32 CAMERA_FPS = 30;
constexpr UINT32 CAMERA_FRAME_BYTES = CAMERA_WIDTH * CAMERA_HEIGHT * 3 / 2;
constexpr UINT32 FRAME_MAGIC = 0x31434c54; // "TLC1" in the little-endian wire packet.
constexpr UINT32 FRAME_VERSION = 1;

#pragma pack(push, 1)
struct FramePacketHeader {
  UINT32 magic;
  UINT32 version;
  UINT32 width;
  UINT32 height;
  UINT32 byteCount;
  UINT32 sequence;
};
#pragma pack(pop)
static_assert(sizeof(FramePacketHeader) == 24, "The desktop pipe protocol must stay stable");

// Minimal COM owner used instead of a third-party COM helper library.
template <typename T>
class ComPtr {
 public:
  ComPtr() = default;
  explicit ComPtr(T* p, bool addRef = false) : p_(p) { if (p_ && addRef) p_->AddRef(); }
  ComPtr(const ComPtr& other) : p_(other.p_) { if (p_) p_->AddRef(); }
  ComPtr(ComPtr&& other) noexcept : p_(other.p_) { other.p_ = nullptr; }
  ComPtr& operator=(const ComPtr& other) {
    if (this != &other) { reset(); p_ = other.p_; if (p_) p_->AddRef(); }
    return *this;
  }
  ComPtr& operator=(ComPtr&& other) noexcept {
    if (this != &other) { reset(); p_ = other.p_; other.p_ = nullptr; }
    return *this;
  }
  ~ComPtr() { reset(); }
  void reset(T* p = nullptr, bool addRef = false) {
    if (p_) p_->Release();
    p_ = p;
    if (p_ && addRef) p_->AddRef();
  }
  T* get() const { return p_; }
  T* operator->() const { return p_; }
  explicit operator bool() const { return p_ != nullptr; }
  T** put() { reset(); return &p_; }
  HRESULT copy_to(T** out) const {
    if (!out) return E_POINTER;
    *out = p_;
    if (p_) p_->AddRef();
    return S_OK;
  }
 private:
  T* p_ = nullptr;
};

extern std::atomic<long> g_moduleObjects;

class FrameStore {
 public:
  static FrameStore& instance();
  void startClient();
  void stopClient();
  bool copyLatest(BYTE* destination, LONG pitch) const;
 private:
  FrameStore() = default;
  ~FrameStore();
  void run();
  mutable std::mutex mutex_;
  std::vector<BYTE> latest_;
  UINT32 sequence_ = 0;
  UINT32 clients_ = 0;
  std::thread reader_;
  HANDLE stopEvent_ = nullptr;
  bool stopping_ = false;
};
