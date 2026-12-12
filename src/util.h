#pragma once
#include <windows.h>

#include <string>

namespace util {

std::wstring W(const std::string& s);
std::string N(const std::wstring& s);

// 1234567 -> "1,234,567".
std::string Thousands(unsigned long long v);

// Documents\My Games\TwoFly (created if missing). All state of TwoFly lives here.
std::wstring DataDir();
std::wstring ExePath();
std::wstring ExeDir();

// Folder of twofly.log: DataDir()\logs, or the folder chosen in SETTINGS (twofly.ini, [twofly] logdir).
std::wstring LogDir();
void SetLogDir(const std::wstring& dir);  // "" = back to the default

// Appends a timestamped line to LogDir()\twofly.log.
void Log(const std::string& line);

// Unicode .ini in DataDir() (created as UTF-16 so names keep every character).
std::wstring IniGet(const wchar_t* file, const std::wstring& section, const wchar_t* key, const wchar_t* def = L"");
void IniSet(const wchar_t* file, const std::wstring& section, const wchar_t* key, const std::wstring& value);
void IniDeleteKey(const wchar_t* file, const std::wstring& section, const wchar_t* key);

std::string ReadFile(const std::wstring& path);
bool WriteFile(const std::wstring& path, const std::string& text);

// HTTPS GET via WinHTTP; false on any error or a status other than 200.
bool HttpsGet(const wchar_t* host, const std::wstring& path, std::string& body, int timeoutMs = 4000);

// Writes a resource (RCDATA) to a file when the file is missing or has another size.
bool ExtractResource(int id, const std::wstring& path);

}  // namespace util
