#include "LocationCatalog.h"
#include "Containers/StringConv.h"
#include <fstream>
#include <stdexcept>
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <winhttp.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace flying::locations
{
#if PLATFORM_WINDOWS
namespace
{
struct Handle
{
  HINTERNET value;
  explicit Handle(HINTERNET handle) : value(handle)
  {
    if (!value)
      throw std::runtime_error("Cannot connect to location repository");
  }
  ~Handle() { WinHttpCloseHandle(value); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
};
} // namespace
#endif

void download(const std::string& url, const fs::path& output, const File& expected, Transfer& transfer)
{
#if PLATFORM_WINDOWS
  const std::wstring address(UTF8_TO_TCHAR(url.c_str()));
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof(parts);
  parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
  if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS ||
      parts.dwExtraInfoLength || !parts.dwHostNameLength)
    throw std::runtime_error("Invalid HTTPS repository");
  const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
  const std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
  Handle session(WinHttpOpen(L"Flying/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
  WinHttpSetTimeouts(session.value, 10000, 10000, 15000, 30000);
  Handle server(WinHttpConnect(session.value, host.c_str(), parts.nPort, 0));
  Handle request(
      WinHttpOpenRequest(server.value, L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE));
  auto offset = fs::exists(output) ? fs::file_size(output) : 0;
  if (offset >= expected.bytes)
    offset = 0;
  const auto range = offset ? L"Range: bytes=" + std::to_wstring(offset) + L"-\r\n" : std::wstring{};
  DWORD status = 0, length = sizeof(status);
  if (!WinHttpSendRequest(request.value, range.c_str(), static_cast<DWORD>(range.size()), nullptr, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.value, nullptr) ||
      !WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status,
                           &length, nullptr) ||
      (status != 200 && status != 206))
    throw std::runtime_error("Location download failed");
  if (status == 200)
    offset = 0;
  transfer.completed += offset;
  std::ofstream file(output, std::ios::binary | (offset ? std::ios::app : std::ios::trunc));
  file.exceptions(std::ios::badbit | std::ios::failbit);
  char buffer[32768];
  while (offset < expected.bytes)
  {
    if (transfer.cancel)
      throw std::runtime_error("Paused");
    DWORD count = 0;
    if (!WinHttpReadData(request.value, buffer, sizeof(buffer), &count) || !count ||
        offset + count > expected.bytes)
      throw std::runtime_error("Incomplete response");
    file.write(buffer, count);
    transfer.completed += count;
    offset += count;
  }
  file.close();
#else
  throw std::runtime_error("Network installation requires Windows");
#endif
}
} // namespace flying::locations
