$entry = "0804:{A1B2C3D4-E5F6-8890-ABCD-EF1234567890}{C3D4E5F6-A7B8-9012-CDEF-123456789012}"
try {
    $list = Get-WinUserLanguageList
    # Remove any old entries for our CLSID
    $toRemove = @()
    foreach ($tip in $list[0].InputMethodTips) {
        if ($tip -match '{A1B2C3D4.*}|{C3D4E5F6.*}') {
            $toRemove += $tip
        }
    }
    foreach ($t in $toRemove) {
        $list[0].InputMethodTips.Remove($t) | Out-Null
        Write-Output "Removed old: $t"
    }
    
    $result = $list[0].InputMethodTips.Add($entry)
    Write-Output "Add '$entry' => $result"
    
    Set-WinUserLanguageList $list -Force
    Write-Output "Language list updated."
} catch {
    Write-Output "ERROR: $_"
}

# Restart ctfmon
Get-Process -Name "ctfmon","TextInputHost" -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
Start-Process "ctfmon.exe"
Write-Output "ctfmon restarted."

# Final check
Write-Output "Current language tips:"
(Get-WinUserLanguageList)[0].InputMethodTips | ForEach-Object { Write-Output "  $_" }
