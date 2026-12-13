#include "camera_common.h"
#include <algorithm>

namespace {
bool waitForIo(HANDLE pipe, OVERLAPPED& overlapped, HANDLE stopEvent, DWORD* bytes) {
  HANDLE waits[] = {overlapped.hEvent, stopEvent};
  for (;;) {
    const DWORD result = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    if (result == WAIT_OBJECT_0 + 1) {
      CancelIoEx(pipe, &overlapped);
      return false;
    }
    if (result != WAIT_OBJECT_0) return false;
    if (GetOverlappedResult(pipe, &overlapped, bytes, FALSE)) return true;
    if (GetLastError() != ERROR_MORE_DATA) return false;
  }
}

bool readExact(HANDLE pipe, HANDLE stopEvent, BYTE* data, DWORD size) {
  DWORD total = 0;
  while (total < size) {
    OVERLAPPED overlapped{};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!overlapped.hEvent) return false;
    DWORD bytes = 0;
    const BOOL ok = ReadFile(pipe, data + total, size - total, &bytes, &overlapped);
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    bool completed = ok != FALSE;
    if (!ok && error == ERROR_IO_PENDING) completed = waitForIo(pipe, overlapped, stopEvent, &bytes);
    CloseHandle(overlapped.hEvent);
    if (!completed || bytes == 0) return false;
    total += bytes;
  }
  return true;
}

void clearFrame(BYTE* destination, LONG pitch) {
  for (UINT32 y = 0; y < CAMERA_HEIGHT; ++y) {
    memset(destination + static_cast<size_t>(y) * pitch, 16, CAMERA_WIDTH);
  }
  BYTE* chroma = destination + static_cast<size_t>(CAMERA_HEIGHT) * pitch;
  for (UINT32 y = 0; y < CAMERA_HEIGHT / 2; ++y) {
    memset(chroma + static_cast<size_t>(y) * pitch, 128, CAMERA_WIDTH);
  }
}
} // namespace

FrameStore& FrameStore::instance() {
  static FrameStore store;
  return store;
}

FrameStore::~FrameStore() {
  if (stopEvent_) CloseHandle(stopEvent_);
}

void FrameStore::startClient() {
  std::lock_guard<std::mutex> lock(mutex_);
  ++clients_;
  if (reader_.joinable()) return;
  stopping_ = false;
  if (!stopEvent_) stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!stopEvent_) { --clients_; return; }
  ResetEvent(stopEvent_);
  reader_ = std::thread(&FrameStore::run, this);
}

void FrameStore::stopClient() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (clients_ == 0) return;
    --clients_;
    if (clients_ != 0) return;
    stopping_ = true;
    if (stopEvent_) SetEvent(stopEvent_);
  }
  if (reader_.joinable()) reader_.join();
  std::lock_guard<std::mutex> lock(mutex_);
  latest_.clear();
  sequence_ = 0;
}

bool FrameStore::copyLatest(BYTE* destination, LONG pitch) const {
  if (!destination || pitch < static_cast<LONG>(CAMERA_WIDTH)) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  if (latest_.size() != CAMERA_FRAME_BYTES) {
    clearFrame(destination, pitch);
    return false;
  }
  const BYTE* source = latest_.data();
  for (UINT32 y = 0; y < CAMERA_HEIGHT; ++y) {
    memcpy(destination + static_cast<size_t>(y) * pitch, source + static_cast<size_t>(y) * CAMERA_WIDTH, CAMERA_WIDTH);
  }
  source += CAMERA_WIDTH * CAMERA_HEIGHT;
  BYTE* chroma = destination + static_cast<size_t>(CAMERA_HEIGHT) * pitch;
  for (UINT32 y = 0; y < CAMERA_HEIGHT / 2; ++y) {
    memcpy(chroma + static_cast<size_t>(y) * pitch, source + static_cast<size_t>(y) * CAMERA_WIDTH, CAMERA_WIDTH);
  }
  return true;
}

void FrameStore::run() {
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) break;
    }
    HANDLE pipe = CreateNamedPipeW(
        TOPLIVECAM_PIPE, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 64 * 1024, 64 * 1024, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
      Sleep(500);
      continue;
    }
    OVERLAPPED connected{};
    connected.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!connected.hEvent) { CloseHandle(pipe); break; }
    const BOOL connectResult = ConnectNamedPipe(pipe, &connected);
    const DWORD connectError = connectResult ? ERROR_SUCCESS : GetLastError();
    DWORD ignored = 0;
    bool ready = connectResult || connectError == ERROR_PIPE_CONNECTED;
    if (!ready && connectError == ERROR_IO_PENDING) ready = waitForIo(pipe, connected, stopEvent_, &ignored);
    CloseHandle(connected.hEvent);

    while (ready) {
      FramePacketHeader header{};
      if (!readExact(pipe, stopEvent_, reinterpret_cast<BYTE*>(&header), sizeof(header))) break;
      if (header.magic != FRAME_MAGIC || header.version != FRAME_VERSION ||
          header.width != CAMERA_WIDTH || header.height != CAMERA_HEIGHT ||
          header.byteCount != CAMERA_FRAME_BYTES) break;
      std::vector<BYTE> incoming(CAMERA_FRAME_BYTES);
      if (!readExact(pipe, stopEvent_, incoming.data(), CAMERA_FRAME_BYTES)) break;
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) break;
      latest_ = std::move(incoming);
      sequence_ = header.sequence;
    }
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) break;
    }
  }
}
