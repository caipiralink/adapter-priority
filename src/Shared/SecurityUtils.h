#pragma once

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <string>

namespace adapter_priority::shared {

// Wraps a security descriptor built via ConvertStringSecurityDescriptorToSecurityDescriptorW.
// Destructor frees via LocalFree. Not copyable.
class SddlDescriptor final {
 public:
  explicit SddlDescriptor(const wchar_t* sddl) {
    (void)ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd_, nullptr);
  }
  ~SddlDescriptor() {
    if (sd_ != nullptr) {
      LocalFree(sd_);
    }
  }

  SddlDescriptor(const SddlDescriptor&) = delete;
  SddlDescriptor& operator=(const SddlDescriptor&) = delete;

  [[nodiscard]] bool ok() const noexcept { return sd_ != nullptr; }
  [[nodiscard]] PSECURITY_DESCRIPTOR get() const noexcept { return sd_; }

 private:
  PSECURITY_DESCRIPTOR sd_ = nullptr;
};

// SYSTEM: Full, Administrators: Full, Authenticated Users: Read. Suitable for registry keys
// whose values the service publishes but only the service should mutate.
inline constexpr wchar_t kAdminWriteUsersReadSddl[] =
    L"D:(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)(A;OICI;GR;;;AU)";

// SYSTEM: Full, Administrators: Full. No user access. Suitable for ephemeral staging dirs
// (e.g. the uninstaller stage2 copy under %ProgramData%).
inline constexpr wchar_t kAdminSystemOnlySddl[] =
    L"D:(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)";

// SYSTEM: Full, Administrators: Full, Users: Read+Execute. Suitable for the install dir
// (Program Files subfolder) so standard users can read binaries but not tamper with them.
inline constexpr wchar_t kInstallDirSddl[] =
    L"D:(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)(A;OICI;GRGX;;;BU)";

// Applies the SDDL-derived DACL (with PROTECTED_DACL_SECURITY_INFORMATION so parent
// inheritance is cut). Returns a Win32 error code (ERROR_SUCCESS on success).
inline DWORD ApplyDaclFromSddl(const std::wstring& path, const wchar_t* sddl,
                               SE_OBJECT_TYPE objectType = SE_FILE_OBJECT) {
  SddlDescriptor descriptor(sddl);
  if (!descriptor.ok()) {
    return GetLastError();
  }

  PACL dacl = nullptr;
  BOOL daclPresent = FALSE;
  BOOL daclDefaulted = FALSE;
  if (!GetSecurityDescriptorDacl(descriptor.get(), &daclPresent, &dacl, &daclDefaulted)) {
    return GetLastError();
  }

  return SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), objectType,
                               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                               nullptr, nullptr, dacl, nullptr);
}

}  // namespace adapter_priority::shared
