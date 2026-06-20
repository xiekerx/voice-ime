# Register VoiceIME TIP in CTF registry so it shows in language list
# Must run after DLL is registered via regsvr32

$DllPath = "E:\qwen_version\voice_cpp\voice_ime_v3.dll"
$CLSID      = "{A1B2C3D4-E5F6-7890-ABCD-EF1234567890}"
$TIPGuid    = "{B2C3D4E5-F6A7-8901-BCDE-F12345678901}"
$ProfileGuid= "{C3D4E5F6-A7B8-9012-CDEF-123456789012}"
$LangID     = "0x00000804"

# HKCU:\Software\Microsoft\CTF\TIP\<TIP-GUID>
$tipKey = "HKCU:\Software\Microsoft\CTF\TIP\$TIPGuid"
if (!(Test-Path $tipKey)) { New-Item -Path $tipKey -Force | Out-Null }
New-ItemProperty -Path $tipKey -Name "Enable" -Value 1 -PropertyType DWord -Force | Out-Null
Write-Output "Set $tipKey\Enable=1"

# LanguageProfile subkey
$lpKey = "$tipKey\LanguageProfile\$LangID\$ProfileGuid"
if (!(Test-Path $lpKey)) { New-Item -Path $lpKey -Force | Out-Null }
New-ItemProperty -Path $lpKey -Name "Enable" -Value 1 -PropertyType DWord -Force | Out-Null
Write-Output "Set $lpKey\Enable=1"

# Also set description value
New-ItemProperty -Path $lpKey -Name "Description" -Value "语音输入" -PropertyType String -Force | Out-Null

# Force ctfmon to pick up changes
Stop-Process -Name "TextInputHost" -Force -ErrorAction SilentlyContinue
Stop-Process -Name "ctfmon" -Force -ErrorAction SilentlyContinue
Start-Process "ctfmon.exe"
Write-Output "Restarted ctfmon, VoiceIME should now appear in Win+Space menu."
