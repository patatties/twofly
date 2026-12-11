#pragma once
#include <windows.h>

#include <string>

namespace util {

std::wstring W(const std::string& s);
std::string N(const std::wstring& s);

// Documents\My Games\TwoFly (created if missing). All state of TwoFly lives here.
std::wstring DataDir();
std::wstring ExePath();
std::wstring ExeDir();

// Appends a timestamped line to DataDir()\logs\twofly.log.
void Log(const std::string& line);

std::string ReadFile(const std::wstring& path);
bool WriteFile(const std::wstring& path, const std::string& text);

// HTTPS GET via WinHTTP; false on any error or a status other than 200.
bool HttpsGet(const wchar_t* host, const std::wstring& path, std::string& body, int timeoutMs = 4000);

// Writes a resource (RCDATA) to a file when the file is missing or has another size.
bool ExtractResource(int id, const std::wstring& path);

}  // namespace util
