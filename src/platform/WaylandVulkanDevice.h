#pragma once

namespace remote::platform {
// Before any Quick scene is created, prefer the compositor's DRM device for
// Vulkan presentation. Leave explicit user selection and other platforms alone.
bool selectCompositorVulkanDevice();

// For Qt Quick's OpenGL path, use the EGL vendor of an NVIDIA Wayland
// compositor when GLVND's default would select Mesa/llvmpipe instead.
// Respects an explicit user-selected EGL vendor.
bool selectCompositorOpenGlVendor();
}
