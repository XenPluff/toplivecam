#include "camera_common.h"
#include <initguid.h>
#include <new>

DEFINE_GUID(IID_IKsControl,
            0x28f54685, 0x06fd, 0x11d2,
            0xb2, 0x7a, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96);

std::atomic<long> g_moduleObjects{0};
static HMODULE g_module = nullptr;

namespace {
struct ModuleObject {
  ModuleObject() { ++g_moduleObjects; }
  virtual ~ModuleObject() { --g_moduleObjects; }
};

template <typename T>
HRESULT setUnknown(T* value, REFIID iid, void** out) {
  if (!out) return E_POINTER;
  *out = nullptr;
  if (!value) return E_POINTER;
  return value->QueryInterface(iid, out);
}

class MediaStream;

class MediaSource final : public IMFMediaSourceEx, public IMFGetService, public IKsControl,
                          public IMFSampleAllocatorControl, private ModuleObject {
 public:
  MediaSource() = default;
  ~MediaSource() override = default;

  HRESULT Initialize(IMFAttributes* activationAttributes);
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IMFMediaSource) || IsEqualIID(iid, IID_IMFMediaSourceEx))
      *out = static_cast<IMFMediaSourceEx*>(this);
    else if (IsEqualIID(iid, IID_IMFGetService)) *out = static_cast<IMFGetService*>(this);
    else if (IsEqualIID(iid, IID_IKsControl)) *out = static_cast<IKsControl*>(this);
    else if (IsEqualIID(iid, IID_IMFSampleAllocatorControl)) *out = static_cast<IMFSampleAllocatorControl*>(this);
    else return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG count = static_cast<ULONG>(InterlockedDecrement(&refs_));
    if (count == 0) delete this;
    return count;
  }

  HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return events_->BeginGetEvent(callback, state);
  }
  HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return events_->EndGetEvent(result, event);
  }
  HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent** event) override {
    ComPtr<IMFMediaEventQueue> queue;
    { std::lock_guard<std::mutex> lock(mutex_); if (shutdown_) return MF_E_SHUTDOWN; queue = events_; }
    return queue->GetEvent(flags, event);
  }
  HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT* value) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return events_->QueueEventParamVar(type, extended, status, value);
  }
  HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) override {
    if (!descriptor) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return presentation_->Clone(descriptor);
  }
  HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* characteristics) override {
    if (!characteristics) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    *characteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Pause() override { return MF_E_INVALID_STATE_TRANSITION; }
  HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat, const PROPVARIANT* position) override;
  HRESULT STDMETHODCALLTYPE Stop() override;
  HRESULT STDMETHODCALLTYPE Shutdown() override;
  HRESULT STDMETHODCALLTYPE GetSourceAttributes(IMFAttributes** attributes) override {
    if (!attributes) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return attributes_.copy_to(attributes);
  }
  HRESULT STDMETHODCALLTYPE GetStreamAttributes(DWORD id, IMFAttributes** attributes) override;
  HRESULT STDMETHODCALLTYPE SetD3DManager(IUnknown*) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetService(REFGUID, REFIID, void** out) override {
    if (out) *out = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
  }
  HRESULT STDMETHODCALLTYPE KsProperty(PKSPROPERTY, ULONG, void*, ULONG, ULONG* returned) override {
    if (returned) *returned = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
  }
  HRESULT STDMETHODCALLTYPE KsMethod(PKSMETHOD, ULONG, void*, ULONG, ULONG* returned) override {
    if (returned) *returned = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
  }
  HRESULT STDMETHODCALLTYPE KsEvent(PKSEVENT, ULONG, void*, ULONG, ULONG* returned) override {
    if (returned) *returned = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
  }
  HRESULT STDMETHODCALLTYPE SetDefaultAllocator(DWORD streamId, IUnknown* allocator) override;
  HRESULT STDMETHODCALLTYPE GetAllocatorUsage(DWORD streamId, DWORD* inputId, MFSampleAllocatorUsage* usage) override {
    if (!inputId || !usage || streamId != 0) return E_INVALIDARG;
    *inputId = streamId;
    *usage = MFSampleAllocatorUsage_UsesProvidedAllocator;
    return S_OK;
  }

 private:
  mutable std::mutex mutex_;
  LONG refs_ = 1;
  bool shutdown_ = false;
  bool started_ = false;
  bool selected_ = false;
  bool feeding_ = false;
  ComPtr<IMFMediaEventQueue> events_;
  ComPtr<IMFPresentationDescriptor> presentation_;
  ComPtr<IMFAttributes> attributes_;
  ComPtr<MediaStream> stream_;
};

class MediaStream final : public IMFMediaStream2, private ModuleObject {
 public:
  HRESULT Initialize(MediaSource* parent) {
    std::lock_guard<std::mutex> lock(mutex_);
    HRESULT hr = parent->QueryInterface(IID_PPV_ARGS(parent_.put()));
    if (FAILED(hr)) return hr;
    hr = MFCreateEventQueue(events_.put());
    if (FAILED(hr)) return hr;

    ComPtr<IMFMediaType> type;
    hr = MFCreateMediaType(type.put());
    if (FAILED(hr)) return hr;
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    type->SetUINT32(MF_MT_DEFAULT_STRIDE, CAMERA_WIDTH);
    type->SetUINT32(MF_MT_AVG_BITRATE, CAMERA_FRAME_BYTES * 8 * CAMERA_FPS);
    MFSetAttributeSize(type.get(), MF_MT_FRAME_SIZE, CAMERA_WIDTH, CAMERA_HEIGHT);
    MFSetAttributeRatio(type.get(), MF_MT_FRAME_RATE, CAMERA_FPS, 1);
    MFSetAttributeRatio(type.get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    IMFMediaType* types[] = {type.get()};
    hr = MFCreateStreamDescriptor(0, 1, types, descriptor_.put());
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaTypeHandler> handler;
    hr = descriptor_->GetMediaTypeHandler(handler.put());
    if (FAILED(hr)) return hr;
    hr = handler->SetCurrentMediaType(type.get());
    if (FAILED(hr)) return hr;
    hr = MFCreateAttributes(attributes_.put(), 4);
    if (FAILED(hr)) return hr;
    setAttributes(attributes_.get());
    setAttributes(descriptor_.get());
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IMFMediaStream) || IsEqualIID(iid, IID_IMFMediaStream2))
      *out = static_cast<IMFMediaStream2*>(this);
    else return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG count = static_cast<ULONG>(InterlockedDecrement(&refs_));
    if (count == 0) delete this;
    return count;
  }
  HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return events_->BeginGetEvent(callback, state);
  }
  HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return events_->EndGetEvent(result, event);
  }
  HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent** event) override {
    ComPtr<IMFMediaEventQueue> queue;
    { std::lock_guard<std::mutex> lock(mutex_); if (shutdown_) return MF_E_SHUTDOWN; queue = events_; }
    return queue->GetEvent(flags, event);
  }
  HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT* value) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return events_->QueueEventParamVar(type, extended, status, value);
  }
  HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** source) override {
    if (!source) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return parent_.copy_to(source);
  }
  HRESULT STDMETHODCALLTYPE GetStreamDescriptor(IMFStreamDescriptor** descriptor) override {
    if (!descriptor) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    return descriptor_.copy_to(descriptor);
  }
  HRESULT STDMETHODCALLTYPE RequestSample(IUnknown* token) override;
  HRESULT STDMETHODCALLTYPE SetStreamState(MF_STREAM_STATE state) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutdown_) return MF_E_SHUTDOWN;
    if (state == MF_STREAM_STATE_RUNNING) return startLocked(false, nullptr);
    if (state == MF_STREAM_STATE_STOPPED) return stopLocked(false);
    if (state == MF_STREAM_STATE_PAUSED && state_ == MF_STREAM_STATE_RUNNING) { state_ = state; return S_OK; }
    return MF_E_INVALID_STATE_TRANSITION;
  }
  HRESULT STDMETHODCALLTYPE GetStreamState(MF_STREAM_STATE* state) override {
    if (!state) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    *state = state_;
    return S_OK;
  }

  HRESULT Start(IMFMediaType* type) {
    std::lock_guard<std::mutex> lock(mutex_);
    return startLocked(true, type);
  }
  HRESULT Stop(bool sendEvent) {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopLocked(sendEvent);
  }
  HRESULT SetAllocator(IMFVideoSampleAllocator* allocator) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == MF_STREAM_STATE_RUNNING) return MF_E_INVALIDREQUEST;
    allocator_.reset(allocator, true);
    return S_OK;
  }
  HRESULT Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    shutdown_ = true;
    state_ = MF_STREAM_STATE_STOPPED;
    parent_.reset();
    allocator_.reset();
    current_.reset();
    if (events_) events_->Shutdown();
    events_.reset();
    return S_OK;
  }

 private:
  static void setAttributes(IMFAttributes* attributes) {
    attributes->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE);
    attributes->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
    attributes->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
    attributes->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
  }
  HRESULT startLocked(bool sendEvent, IMFMediaType* type) {
    if (shutdown_) return MF_E_SHUTDOWN;
    if (type) current_.reset(type, true);
    if (!current_) {
      ComPtr<IMFMediaTypeHandler> handler;
      HRESULT hr = descriptor_->GetMediaTypeHandler(handler.put());
      if (FAILED(hr)) return hr;
      hr = handler->GetCurrentMediaType(current_.put());
      if (FAILED(hr)) return hr;
    }
    if (!allocator_) {
      HRESULT hr = MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(allocator_.put()));
      if (FAILED(hr)) return hr;
    }
    HRESULT hr = allocator_->InitializeSampleAllocator(10, current_.get());
    if (FAILED(hr)) return hr;
    state_ = MF_STREAM_STATE_RUNNING;
    if (sendEvent) return events_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
    return S_OK;
  }
  HRESULT stopLocked(bool sendEvent) {
    state_ = MF_STREAM_STATE_STOPPED;
    if (sendEvent && events_) return events_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
    return S_OK;
  }

  mutable std::mutex mutex_;
  LONG refs_ = 1;
  bool shutdown_ = false;
  MF_STREAM_STATE state_ = MF_STREAM_STATE_STOPPED;
  ComPtr<IMFMediaSource> parent_;
  ComPtr<IMFMediaEventQueue> events_;
  ComPtr<IMFStreamDescriptor> descriptor_;
  ComPtr<IMFAttributes> attributes_;
  ComPtr<IMFVideoSampleAllocator> allocator_;
  ComPtr<IMFMediaType> current_;
};

HRESULT MediaSource::Initialize(IMFAttributes* activationAttributes) {
  std::lock_guard<std::mutex> lock(mutex_);
  HRESULT hr = MFCreateEventQueue(events_.put());
  if (FAILED(hr)) return hr;
  hr = MFCreateAttributes(attributes_.put(), 2);
  if (FAILED(hr)) return hr;
  if (activationAttributes) activationAttributes->CopyAllItems(attributes_.get());

  ComPtr<IMFSensorProfileCollection> profiles;
  ComPtr<IMFSensorProfile> legacy;
  hr = MFCreateSensorProfileCollection(profiles.put());
  if (FAILED(hr)) return hr;
  hr = MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, legacy.put());
  if (FAILED(hr)) return hr;
  hr = legacy->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))");
  if (FAILED(hr)) return hr;
  hr = profiles->AddProfile(legacy.get());
  if (FAILED(hr)) return hr;
  hr = attributes_->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, profiles.get());
  if (FAILED(hr)) return hr;

  stream_.reset(new (std::nothrow) MediaStream());
  if (!stream_) return E_OUTOFMEMORY;
  hr = stream_->Initialize(this);
  if (FAILED(hr)) return hr;
  ComPtr<IMFStreamDescriptor> descriptor;
  hr = stream_->GetStreamDescriptor(descriptor.put());
  if (FAILED(hr)) return hr;
  IMFStreamDescriptor* descriptors[] = {descriptor.get()};
  hr = MFCreatePresentationDescriptor(1, descriptors, presentation_.put());
  if (FAILED(hr)) return hr;
  FrameStore::instance().startClient();
  feeding_ = true;
  return S_OK;
}

HRESULT MediaSource::Start(IMFPresentationDescriptor* descriptor, const GUID* timeFormat, const PROPVARIANT* position) {
  if (!descriptor || !position) return E_INVALIDARG;
  if (timeFormat && !IsEqualGUID(*timeFormat, GUID_NULL)) return MF_E_UNSUPPORTED_TIME_FORMAT;
  std::lock_guard<std::mutex> lock(mutex_);
  if (shutdown_) return MF_E_SHUTDOWN;
  DWORD count = 0;
  HRESULT hr = descriptor->GetStreamDescriptorCount(&count);
  if (FAILED(hr) || count != 1) return FAILED(hr) ? hr : E_INVALIDARG;
  BOOL selected = FALSE;
  ComPtr<IMFStreamDescriptor> streamDescriptor;
  hr = descriptor->GetStreamDescriptorByIndex(0, &selected, streamDescriptor.put());
  if (FAILED(hr)) return hr;
  if (selected) {
    hr = presentation_->SelectStream(0);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaTypeHandler> handler;
    ComPtr<IMFMediaType> type;
    hr = streamDescriptor->GetMediaTypeHandler(handler.put());
    if (FAILED(hr)) return hr;
    hr = handler->GetCurrentMediaType(type.put());
    if (FAILED(hr)) return hr;
    ComPtr<IUnknown> streamUnknown;
    hr = stream_->QueryInterface(IID_PPV_ARGS(streamUnknown.put()));
    if (FAILED(hr)) return hr;
    hr = events_->QueueEventParamUnk(selected_ ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK, streamUnknown.get());
    if (FAILED(hr)) return hr;
    hr = stream_->Start(type.get());
    if (FAILED(hr)) return hr;
  } else if (selected_) {
    presentation_->DeselectStream(0);
    stream_->Stop(false);
  }
  selected_ = selected != FALSE;
  PROPVARIANT startTime{};
  startTime.vt = VT_I8;
  startTime.hVal.QuadPart = MFGetSystemTime();
  hr = events_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &startTime);
  if (FAILED(hr)) return hr;
  started_ = true;
  return S_OK;
}

HRESULT MediaSource::Stop() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (shutdown_) return MF_E_SHUTDOWN;
  stream_->Stop(true);
  presentation_->DeselectStream(0);
  selected_ = false;
  started_ = false;
  PROPVARIANT stopTime{};
  stopTime.vt = VT_I8;
  stopTime.hVal.QuadPart = MFGetSystemTime();
  return events_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &stopTime);
}

HRESULT MediaSource::Shutdown() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (shutdown_) return S_OK;
  shutdown_ = true;
  if (stream_) stream_->Shutdown();
  stream_.reset();
  if (events_) events_->Shutdown();
  events_.reset();
  presentation_.reset();
  attributes_.reset();
  if (feeding_) FrameStore::instance().stopClient();
  feeding_ = false;
  return S_OK;
}

HRESULT MediaSource::GetStreamAttributes(DWORD id, IMFAttributes** attributes) {
  if (!attributes || id != 0) return E_INVALIDARG;
  std::lock_guard<std::mutex> lock(mutex_);
  if (shutdown_) return MF_E_SHUTDOWN;
  ComPtr<IMFAttributes> result;
  HRESULT hr = MFCreateAttributes(result.put(), 4);
  if (FAILED(hr)) return hr;
  result->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE);
  result->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
  result->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
  result->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
  return result.copy_to(attributes);
}

HRESULT MediaSource::SetDefaultAllocator(DWORD streamId, IUnknown* allocator) {
  if (!allocator || streamId != 0) return E_INVALIDARG;
  ComPtr<IMFVideoSampleAllocator> videoAllocator;
  HRESULT hr = allocator->QueryInterface(IID_PPV_ARGS(videoAllocator.put()));
  if (FAILED(hr)) return hr;
  std::lock_guard<std::mutex> lock(mutex_);
  if (shutdown_) return MF_E_SHUTDOWN;
  return stream_->SetAllocator(videoAllocator.get());
}

HRESULT MediaStream::RequestSample(IUnknown* token) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (shutdown_) return MF_E_SHUTDOWN;
  if (state_ != MF_STREAM_STATE_RUNNING || !allocator_) return MF_E_INVALIDREQUEST;
  ComPtr<IMFSample> sample;
  HRESULT hr = allocator_->AllocateSample(sample.put());
  if (FAILED(hr)) return hr;
  ComPtr<IMFMediaBuffer> buffer;
  hr = sample->GetBufferByIndex(0, buffer.put());
  if (FAILED(hr)) return hr;
  ComPtr<IMF2DBuffer2> buffer2d;
  hr = buffer->QueryInterface(IID_PPV_ARGS(buffer2d.put()));
  if (FAILED(hr)) return hr;
  BYTE* scanline = nullptr;
  BYTE* start = nullptr;
  LONG pitch = 0;
  DWORD length = 0;
  hr = buffer2d->Lock2DSize(MF2DBuffer_LockFlags_Write, &scanline, &pitch, &start, &length);
  if (FAILED(hr)) return hr;
  if (pitch < 0 || length < static_cast<DWORD>(pitch) * CAMERA_HEIGHT * 3 / 2) {
    buffer2d->Unlock2D();
    return MF_E_UNEXPECTED;
  }
  FrameStore::instance().copyLatest(scanline, pitch);
  hr = buffer2d->Unlock2D();
  if (FAILED(hr)) return hr;
  sample->SetSampleTime(MFGetSystemTime());
  sample->SetSampleDuration(10'000'000 / CAMERA_FPS);
  if (token) sample->SetUnknown(MFSampleExtension_Token, token);
  return events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.get());
}

} // namespace

// The source activation attribute forwarder is kept separate to make every
// IMFAttributes vtable signature explicit and easy to compare with the SDK.
class AttributeActivate final : public IMFActivate, private ModuleObject {
 public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!IsEqualIID(iid, IID_IUnknown) && !IsEqualIID(iid, IID_IMFActivate)) return E_NOINTERFACE;
    *out = static_cast<IMFActivate*>(this); AddRef(); return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
  ULONG STDMETHODCALLTYPE Release() override { ULONG n = InterlockedDecrement(&refs_); if (!n) delete this; return n; }
  HRESULT STDMETHODCALLTYPE ActivateObject(REFIID iid, void** out) override {
    if (!out) return E_POINTER; *out = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!source_) {
      ComPtr<MediaSource> created(new (std::nothrow) MediaSource());
      if (!created) return E_OUTOFMEMORY;
      HRESULT hr = created->Initialize(attributes_.get());
      if (FAILED(hr)) return hr;
      source_ = std::move(created);
    }
    return source_->QueryInterface(iid, out);
  }
  HRESULT STDMETHODCALLTYPE ShutdownObject() override { std::lock_guard<std::mutex> lock(mutex_); if (source_) source_->Shutdown(); return S_OK; }
  HRESULT STDMETHODCALLTYPE DetachObject() override { std::lock_guard<std::mutex> lock(mutex_); source_.reset(); return S_OK; }
#define FWD0(N) HRESULT STDMETHODCALLTYPE N() override { HRESULT h=ensure(); return FAILED(h)?h:attributes_->N(); }
#define FWD1(N,A,a) HRESULT STDMETHODCALLTYPE N(A a) override { HRESULT h=ensure(); return FAILED(h)?h:attributes_->N(a); }
#define FWD2(N,A,a,B,b) HRESULT STDMETHODCALLTYPE N(A a,B b) override { HRESULT h=ensure(); return FAILED(h)?h:attributes_->N(a,b); }
#define FWD3(N,A,a,B,b,C,c) HRESULT STDMETHODCALLTYPE N(A a,B b,C c) override { HRESULT h=ensure(); return FAILED(h)?h:attributes_->N(a,b,c); }
#define FWD4(N,A,a,B,b,C,c,D,d) HRESULT STDMETHODCALLTYPE N(A a,B b,C c,D d) override { HRESULT h=ensure(); return FAILED(h)?h:attributes_->N(a,b,c,d); }
  FWD2(GetItem,REFGUID,k,PROPVARIANT*,v)
  FWD2(GetItemType,REFGUID,k,MF_ATTRIBUTE_TYPE*,t)
  FWD3(CompareItem,REFGUID,k,REFPROPVARIANT,v,BOOL*,r)
  FWD3(Compare,IMFAttributes*,t,MF_ATTRIBUTES_MATCH_TYPE,m,BOOL*,r)
  FWD2(GetUINT32,REFGUID,k,UINT32*,v)
  FWD2(GetUINT64,REFGUID,k,UINT64*,v)
  FWD2(GetDouble,REFGUID,k,double*,v)
  FWD2(GetGUID,REFGUID,k,GUID*,v)
  FWD2(GetStringLength,REFGUID,k,UINT32*,v)
  FWD4(GetString,REFGUID,k,LPWSTR,v,UINT32,n,UINT32*,l)
  FWD3(GetAllocatedString,REFGUID,k,LPWSTR*,v,UINT32*,l)
  FWD2(GetBlobSize,REFGUID,k,UINT32*,v)
  FWD4(GetBlob,REFGUID,k,UINT8*,b,UINT32,n,UINT32*,l)
  FWD3(GetAllocatedBlob,REFGUID,k,UINT8**,b,UINT32*,l)
  FWD3(GetUnknown,REFGUID,k,REFIID,i,LPVOID*,v)
  FWD2(SetItem,REFGUID,k,REFPROPVARIANT,v)
  FWD1(DeleteItem,REFGUID,k)
  FWD0(DeleteAllItems)
  FWD2(SetUINT32,REFGUID,k,UINT32,v)
  FWD2(SetUINT64,REFGUID,k,UINT64,v)
  FWD2(SetDouble,REFGUID,k,double,v)
  FWD2(SetGUID,REFGUID,k,REFGUID,v)
  FWD2(SetString,REFGUID,k,LPCWSTR,v)
  FWD3(SetBlob,REFGUID,k,const UINT8*,b,UINT32,n)
  FWD2(SetUnknown,REFGUID,k,IUnknown*,v)
  FWD0(LockStore)
  FWD0(UnlockStore)
  FWD1(GetCount,UINT32*,n)
  FWD3(GetItemByIndex,UINT32,n,GUID*,k,PROPVARIANT*,v)
  FWD1(CopyAllItems,IMFAttributes*,d)
#undef FWD0
#undef FWD1
#undef FWD2
#undef FWD3
#undef FWD4
 private:
  HRESULT ensure() { return attributes_ ? S_OK : MFCreateAttributes(attributes_.put(), 4); }
  std::mutex mutex_;
  LONG refs_ = 1;
  ComPtr<IMFAttributes> attributes_;
  ComPtr<MediaSource> source_;
};

class SourceFactory final : public IClassFactory, private ModuleObject {
 public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER; *out = nullptr;
    if (!IsEqualIID(iid,IID_IUnknown) && !IsEqualIID(iid,IID_IClassFactory)) return E_NOINTERFACE;
    *out=static_cast<IClassFactory*>(this); AddRef(); return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
  ULONG STDMETHODCALLTYPE Release() override { ULONG n=InterlockedDecrement(&refs_); if(!n) delete this; return n; }
  HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** out) override {
    if (outer) return CLASS_E_NOAGGREGATION;
    ComPtr<AttributeActivate> instance(new (std::nothrow) AttributeActivate());
    if (!instance) return E_OUTOFMEMORY;
    return instance->QueryInterface(iid, out);
  }
  HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override { if (lock) InterlockedIncrement(&g_locks); else InterlockedDecrement(&g_locks); return S_OK; }
 static LONG g_locks;
 private:
  LONG refs_ = 1;
};
LONG SourceFactory::g_locks = 0;

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) { g_module = module; DisableThreadLibraryCalls(module); }
  return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID* out) {
  if (!out) return E_POINTER;
  *out = nullptr;
  if (!IsEqualGUID(clsid, CLSID_TOPLIVECAM_MEDIA_SOURCE)) return CLASS_E_CLASSNOTAVAILABLE;
  ComPtr<SourceFactory> factory(new (std::nothrow) SourceFactory());
  if (!factory) return E_OUTOFMEMORY;
  return factory->QueryInterface(iid, out);
}

STDAPI DllCanUnloadNow() {
  return g_moduleObjects.load() == 0 && SourceFactory::g_locks == 0 ? S_OK : S_FALSE;
}
