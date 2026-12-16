# A stand-in for api.github.com and github.com on this PC, for background tests of CHECK FOR UPDATES (src/releases.cpp).
# Usage: powershell -ExecutionPolicy Bypass -File tools\test-github.ps1 -Folder <folder> [-Port 8461]
#   <folder>\<repo>.json   the API's answer for that repo (/repos/patatties/<repo>/releases); no file = 404
#   <folder>\<repo>.atom   the feed (/patatties/<repo>/releases.atom), with an ETag; no file = 404
#   <folder>\<repo>.latest the tag that /patatties/<repo>/releases/latest redirects to; no file = 404 (all pre-releases)
#   <folder>\mode.txt      read again for every request: "ok", "limit" (the API says 403, with the reset time), "weblimit"
#                          (github.com says 429), "error" (500) or "garbage", and optionally a delay in milliseconds and
#                          the remaining number of API requests: "ok 800 42"
#   <folder>\requests.txt  what was asked and answered
# Then start TwoFly with TWOFLY_TESTMODE=1 and TWOFLY_TEST_API=http://127.0.0.1:<port>. Ends with: <folder>\stop.txt
param([Parameter(Mandatory)][string]$Folder, [int]$Port = 8461)
$ErrorActionPreference = 'Stop'
$listener = New-Object Net.Sockets.TcpListener ([Net.IPAddress]::Loopback, $Port)
$listener.Start()
$reset = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + 1800
try {
    while (-not (Test-Path "$Folder\stop.txt")) {
        if (-not $listener.Pending()) { Start-Sleep -Milliseconds 20; continue }
        $client = $listener.AcceptTcpClient()
        $stream = $client.GetStream()
        $stream.ReadTimeout = 2000
        try {
            $reader = New-Object IO.StreamReader $stream
            $first = $reader.ReadLine()
            $match = ''
            while ($line = $reader.ReadLine()) { if ($line -match '^If-None-Match: (.*)$') { $match = $Matches[1] } }
            $mode = @('ok')
            if (Test-Path "$Folder\mode.txt") { $mode = @((Get-Content "$Folder\mode.txt" -Raw).Trim() -split '\s+') }
            if ($mode.Count -gt 1) { Start-Sleep -Milliseconds ([int]$mode[1]) }
            $left = if ($mode.Count -gt 2) { $mode[2] } else { 50 }
            $repo = '?'; $kind = '?'
            if ($first -match '^GET /repos/patatties/([\w.-]+)/releases') { $repo = $Matches[1]; $kind = 'api' }
            elseif ($first -match '^GET /patatties/([\w.-]+)/releases\.atom') { $repo = $Matches[1]; $kind = 'feed' }
            elseif ($first -match '^GET /patatties/([\w.-]+)/releases/latest') { $repo = $Matches[1]; $kind = 'latest' }
            $file = "$Folder\$repo." + @{ api = 'json'; feed = 'atom'; latest = 'latest'; '?' = 'none' }[$kind]
            $body = [byte[]]@()
            $etag = ''
            $location = ''
            $status = '200 OK'
            if ($mode[0] -eq 'limit' -and $kind -eq 'api') { $status = '403 rate limit exceeded'; $left = 0 }
            elseif ($mode[0] -eq 'weblimit' -and $kind -ne 'api') { $status = '429 Too Many Requests' }
            elseif ($mode[0] -eq 'error') { $status = '500 Internal Server Error' }
            elseif ($mode[0] -eq 'garbage') { $body = [Text.Encoding]::UTF8.GetBytes('<html>Please log in</html>') }
            elseif (-not (Test-Path $file)) { $status = '404 Not Found' }
            elseif ($kind -eq 'latest') {
                $status = '302 Found'
                $location = "https://github.com/patatties/$repo/releases/tag/$((Get-Content $file -Raw).Trim())"
            } else {
                $body = [IO.File]::ReadAllBytes($file)
                $sha = [Security.Cryptography.SHA1]::Create().ComputeHash($body)
                $etag = 'W/"' + [BitConverter]::ToString($sha).Replace('-', '') + '"'
                if ($match -eq $etag) { $status = '304 Not Modified'; $body = [byte[]]@() }
            }
            $head = "HTTP/1.1 $status`r`nDate: $([DateTime]::UtcNow.ToString('r'))`r`nX-RateLimit-Remaining: $left`r`n" +
                "X-RateLimit-Reset: $reset`r`nConnection: close`r`nContent-Length: $($body.Length)`r`n"
            if ($etag) { $head += "ETag: $etag`r`n" }
            if ($location) { $head += "Location: $location`r`n" }
            if ($status -like '429*') { $head += "Retry-After: 120`r`n" }
            $bytes = [Text.Encoding]::ASCII.GetBytes("$head`r`n")
            $stream.Write($bytes, 0, $bytes.Length)
            $stream.Write($body, 0, $body.Length)
            Add-Content "$Folder\requests.txt" "$(Get-Date -Format HH:mm:ss.fff) $kind $repo $status"
        } catch { Add-Content "$Folder\requests.txt" "failed: $_" } finally { $client.Close() }
    }
} finally { $listener.Stop() }
