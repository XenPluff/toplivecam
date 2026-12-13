#include "camera_common.h"
#include <mfvirtualcamera.h>
#include <iostream>
#include <string>

namespace {
void printJson(const char* state, HRESULT error = S_OK) {
  std::cout << "{\"state\":\"" << state << "\",\"error\":" << static_cast<unsigned long>(error) << "}" << std::endl;
}

HRESULT registerServer(HKEY root, const wchar_t* path) {
  HKEY key = nullptr;
  wchar_t clsidPath[256];
  wcscpy_s(clsidPath, L"Software\\Classes\\CLSID\\");
  wcscat_s(clsidPath, TOPLIVECAM_CLSID_TEXT);
  LONG result = RegCreateKeyExW(root, clsidPath, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
  if (result != ERROR_SUCCESS) return HRESULT_FROM_WIN32(result);
  result = RegSetValueExW(key, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(L"TopLiveCam Camera"), 46);
  if (result == ERROR_SUCCESS) {
    HKEY server = nullptr;
    result = RegCreateKeyExW(key, L"InprocServer32", 0, nullptr, 0, KEY_WRITE, nullptr, &server, nullptr);
    if (result == ERROR_SUCCESS) {
      result = RegSetValueExW(server, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(path),
                              static_cast<DWORD>((wcslen(path) + 1) * sizeof(wchar_t)));
      const wchar_t threading[] = L"Both";
      if (result == ERROR_SUCCESS)
        result = RegSetValueExW(server, L"ThreadingModel", 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(threading), sizeof(threading));
      RegCloseKey(server);
    }
  }
  RegCloseKey(key);
  return result == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(result);
}

void unregisterServer() {
  HKEY key = nullptr;
  wchar_t clsidPath[256];
  wcscpy_s(clsidPath, L"Software\\Classes\\CLSID\\");
  wcscat_s(clsidPath, TOPLIVECAM_CLSID_TEXT);
  if (RegOpenKeyExW(HKEY_CURRENT_USER, clsidPath, 0, KEY_WRITE, &key) == ERROR_SUCCESS) {
    RegDeleteTreeW(key, L"InprocServer32");
    RegCloseKey(key);
  }
  RegDeleteKeyW(HKEY_CURRENT_USER, clsidPath);
}
} // namespace

int wmain() {
  wchar_t modulePath[MAX_PATH]{};
  if (!GetModuleFileNameW(nullptr, modulePath, MAX_PATH)) { printJson("error", HRESULT_FROM_WIN32(GetLastError())); return 1; }
  std::wstring dllPath(modulePath);
  const size_t slash = dllPath.find_last_of(L"\\/");
  dllPath = slash == std::wstring::npos ? L"TopLiveCam.Camera.dll" : dllPath.substr(0, slash + 1) + L"TopLiveCam.Camera.dll";

  HRESULT hr = registerServer(HKEY_CURRENT_USER, dllPath.c_str());
  if (FAILED(hr)) { printJson("error", hr); return 1; }
  hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(hr)) { unregisterServer(); printJson("error", hr); return 1; }
  hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
  if (FAILED(hr)) { CoUninitialize(); unregisterServer(); printJson("error", hr); return 1; }

  IMFVirtualCamera* camera = nullptr;
  hr = MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_Session,
      MFVirtualCameraAccess_CurrentUser, L"TopLiveCam", TOPLIVECAM_CLSID_TEXT, nullptr, 0, &camera);
  if (SUCCEEDED(hr)) hr = camera->Start(nullptr);
  if (FAILED(hr)) {
    if (camera) { camera->Shutdown(); camera->Release(); }
    MFShutdown(); CoUninitialize(); unregisterServer(); printJson("error", hr); return 1;
  }

  printJson("ready");
  std::string command;
  while (std::getline(std::cin, command)) {
    if (command == "stop") break;
  }
  camera->Stop();
  camera->Shutdown();
  camera->Release();
  MFShutdown();
  CoUninitialize();
  unregisterServer();
  printJson("stopped");
  return 0;
}
