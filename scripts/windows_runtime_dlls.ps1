# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

# Shared Windows runtime DLL classification and package-local OS-shim refusal.
# The exact names belong to the supported Windows OS, not to an app-local package.

function Test-IsSystemDll {
    param([string]$Name)

    $lower = $Name.ToLowerInvariant()
    if ($lower -like "api-ms-win-*.dll" -or $lower -like "ext-ms-*.dll") {
        return $true
    }

    $systemDlls = @(
        "advapi32.dll",
        # Windows Authz resource-manager API (authz.h / Authz.lib).
        "authz.dll",
        "bcrypt.dll",
        # Bluetooth's control panel library (a .cpl by name, a DLL in form), System32 only: Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "bthprops.cpl",
        # Configuration Manager API (device enumeration): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "cfgmgr32.dll",
        # Common Controls: Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "comctl32.dll",
        "comdlg32.dll",
        "crypt32.dll",
        # DirectComposition: Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "dcomp.dll",
        # Windows Direct3D runtimes, imported by Qt Gui and the Windows platform plugin.
        # API DLL contracts: Direct3DCreate9, D3D11CreateDevice and D3D12CreateDevice.
        "d3d9.dll",
        "d3d11.dll",
        "d3d12.dll",
        # DbgHelp is a Windows System32 component. CrashReporter links dbghelp.lib for
        # MiniDumpWriteDump; copying a private dbghelp.dll beside the app would replace the
        # serviced OS implementation and is neither required nor desirable.
        "dbghelp.dll",
        # DHCP client API: Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "dhcpcsvc.dll",
        "dnsapi.dll",
        "dwmapi.dll",
        # Windows DirectWrite factory API (DWriteCreateFactory / Dwrite.lib).
        "dwrite.dll",
        "dxgi.dll",
        # Font subsetting API (CreateFontPackage): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "fontsub.dll",
        "gdi32.dll",
        # HID class driver API (WebHID): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "hid.dll",
        # Windows ICU C APIs: icuuc/icuin are OS components since Windows 10 1703;
        # the combined icu.dll is provided by Windows 10 1903 and later.
        # Do not match versioned private ICU libraries such as icuuc78.dll.
        # https://learn.microsoft.com/en-us/windows/win32/intl/international-components-for-unicode--icu-
        "icu.dll",
        "icuin.dll",
        "icuuc.dll",
        # Windows image-helper API (MapFileAndCheckSumW / Imagehlp.lib).
        "imagehlp.dll",
        "imm32.dll",
        "iphlpapi.dll",
        "kernel32.dll",
        # Windows network-provider routing API (winnetwk.h / Mpr.lib).
        "mpr.dll",
        # Media Foundation (absent on Windows N editions without the Media Feature Pack): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "mf.dll",
        # Media Foundation platform (absent on N editions without the Media Feature Pack): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "mfplat.dll",
        # Media Foundation source reader (absent on N editions without the Media Feature Pack): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "mfreadwrite.dll",
        # Multimedia device enumeration (Core Audio): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "mmdevapi.dll",
        # Windows Installer API (MsiGetProductInfoW / Msi.lib): the leftover scan asks it where an
        # MSI product put its files. System32 only.
        "msi.dll",
        "msimg32.dll",
        # The .NET Framework's runtime shim (System32): every managed assembly imports it.
        # sak_script_types.dll, the scripts' types, is one; only Windows PowerShell loads it.
        "mscoree.dll",
        # Windows Color System (ICM) API, imported by Qt's Windows platform plugin (qwindows.dll)
        # for monitor color profiles. System32 only.
        "mscms.dll",
        # The Windows-protected CRT used by the bundled D3D compiler is not the
        # versioned MSVC redistributable runtime (msvcr100.dll, vcruntime140.dll, etc.).
        "msvcrt.dll",
        # Windows CNG key storage API used by Qt Schannel (NCryptOpenStorageProvider).
        "ncrypt.dll",
        "netapi32.dll",
        # Windows native runtime, also used by Qt's Windows platform implementation.
        "ntdll.dll",
        "ole32.dll",
        "oleacc.dll",
        "oleaut32.dll",
        # Performance Data Helper: Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "pdh.dll",
        "powrprof.dll",
        # Property System: Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "propsys.dll",
        # Windows RPC runtime (RpcStringFreeW / Rpcrt4.lib).
        "rpcrt4.dll",
        "rstrtmgr.dll",
        "secur32.dll",
        "setupapi.dll",
        "shell32.dll",
        "shlwapi.dll",
        # Windows UI Automation provider API (UiaReturnRawElementProvider).
        "uiautomationcore.dll",
        # URL moniker API: Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "urlmon.dll",
        "user32.dll",
        "userenv.dll",
        "uxtheme.dll",
        "version.dll",
        # Windows Virtual Disk API, supplied by the OS rather than the application package.
        # https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/nf-virtdisk-attachvirtualdisk
        "virtdisk.dll",
        "winhttp.dll",
        "winmm.dll",
        # Windows Trust Verification API, System32 only and never redistributable.
        # ChocolateyManager calls WinVerifyTrust to Authenticode-check the installer it
        # is about to run, which is what put this in the import table.
        "wintrust.dll",
        # The Windows print spooler's client (a .drv by name, a DLL in form), System32 only:
        # Qt6PrintSupport imports it, and Qt WebEngine imports Qt6PrintSupport (W3).
        "winspool.drv",
        # WinUSB API (WebUSB): Qt6WebEngineCore.dll (Chromium) imports it (W3)
        "winusb.dll",
        "wlanapi.dll",
        # Windows session-information API (WTSQuerySessionInformationW / Wtsapi32.lib).
        "wtsapi32.dll",
        "ws2_32.dll"
    )

    return $systemDlls -contains $lower
}

function Assert-NoPackageSystemDlls {
    param([Parameter(Mandatory = $true)][string]$Directory)

    # Inspect the app's package-local DLL search directory, including hidden files.
    # This is a refusal, not cleanup: existing build or package files are never deleted.
    $leaked = @(Get-ChildItem -LiteralPath $Directory -Filter "*.dll" -File -Force -ErrorAction Stop |
        Where-Object { Test-IsSystemDll $_.Name })
    if ($leaked.Count -gt 0) {
        $names = ($leaked | ForEach-Object { $_.Name } | Sort-Object) -join ", "
        throw "Package contains app-local Windows system DLL(s): $names. Use target Windows components instead."
    }
}
