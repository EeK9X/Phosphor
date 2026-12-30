mkdir res | Out-Null
Get-ChildItem C:\,D:\ -Recurse -Force -Filter D3D12Core.dll -ErrorAction SilentlyContinue | % { "$($_.FullName) $($_.VersionInfo.FileVersion) $($_.Length)" }
exit 0
