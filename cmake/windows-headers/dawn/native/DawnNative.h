// Dawn's DLL is built with MSVC. Its C API is the same for every compiler, but Aurora also
// fills in this one C++ struct, which MinGW would get wrong twice: the constructor's name
// doesn't link, and the first member would go into the base's tail padding, where MSVC
// leaves a gap. So it is declared here with MSVC's layout.
#pragma once

#define DawnInstanceDescriptor DawnInstanceDescriptorOriginal
#include_next <dawn/native/DawnNative.h>
#undef DawnInstanceDescriptor

#include <cstddef>

namespace dawn::native {

struct DawnInstanceDescriptor : wgpu::ChainedStruct {
  DawnInstanceDescriptor() { sType = wgpu::SType::DawnInstanceDescriptor; }

  alignas(wgpu::ChainedStruct) uint32_t additionalRuntimeSearchPathsCount = 0;
  const char* const* additionalRuntimeSearchPaths = nullptr;
  dawn::platform::Platform* platform = nullptr;
  BackendValidationLevel backendValidationLevel = BackendValidationLevel::Disabled;
  bool beginCaptureOnStartup = false;
  WGPULoggingCallbackInfo loggingCallbackInfo = WGPU_LOGGING_CALLBACK_INFO_INIT;

  void SetLoggingCallback(wgpu::LoggingCallback<void>* callback) {
    loggingCallbackInfo.callback = [](WGPULoggingType type, WGPUStringView message, void* function, void*) {
      reinterpret_cast<wgpu::LoggingCallback<void>*>(function)(static_cast<wgpu::LoggingType>(type), message);
    };
    loggingCallbackInfo.userdata1 = reinterpret_cast<void*>(callback);
  }
};

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
static_assert(offsetof(DawnInstanceDescriptor, additionalRuntimeSearchPathsCount) == 16);
static_assert(offsetof(DawnInstanceDescriptor, backendValidationLevel) == 40);
static_assert(offsetof(DawnInstanceDescriptor, loggingCallbackInfo) == 48);
#pragma clang diagnostic pop

}  // namespace dawn::native
