# Remove VoiceIME from Windows language list
$entry1 = "{A1B2C3D4-E5F6-7890-ABCD-EF1234567890}"
$entry2 = "{A1B2C3D4-E5F6-8890-ABCD-EF1234567890}"
$list = Get-WinUserLanguageList
$toRemove = @()
foreach ($tip in $list[0].InputMethodTips) {
    if ($tip -match $entry1 -or $tip -match $entry2) {
        $toRemove += $tip
    }
}
foreach ($t in $toRemove) {
    $list[0].InputMethodTips.Remove($t) | Out-Null
    Write-Output "Removed: $t"
}
Set-WinUserLanguageList $list -Force
Write-Output "Language list cleaned."
