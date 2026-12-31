#pragma once
// Files packed inside our exe as .cab resources (see app.rc and tools\make-engine.ps1).
#include <filesystem>
#include <string>

enum : int { BUNDLE_RGB = 2, BUNDLE_FANS = 3 };    // RCDATA ids in app.rc

// Folder name for this exact version of the bundle, e.g. "engine-1a2b3c4d".
std::wstring BundleName(int resource, const wchar_t* prefix);

// Unpacks the bundle into base\<BundleName> unless it is already there, and removes other versions.
// `proof` is a file that must exist in it. Returns the folder, or an empty path on failure.
std::filesystem::path UnpackBundle(int resource, const std::filesystem::path& base, const wchar_t* prefix, const wchar_t* proof);
