# MttVDD detection, shared by prerequisites\install-prerequisites.ps1 and scripts\install-service.ps1.
#
# MttVDD is the OPTIONAL persistent virtual display driver (VirtualDrivers/Virtual-Display-Driver, also
# called itsmikethetech VDD). It is not Apollo's SudoVDA, and not the Sunshine or Amyuni (usbmmidd)
# virtual display drivers that can sit on the same host.
#
# It is detected by its HARDWARE ID, Root\MttVDD, which is what Device Manager shows for it. Both older
# checks were wrong in opposite directions, measured on the reference host (2026-12-03: two MttVDD
# devices installed, four virtual display drivers in all):
#   - install-service.ps1 looked for a Windows SERVICE named VirtualDisplayDriver. This host has none,
#     so it printed "MttVDD not installed" with two MttVDD devices present.
#   - install-prerequisites.ps1 matched any FriendlyName containing VDD, Virtual Display or MTT (except
#     SudoMaker). That also matches "USB Mobile Monitor Virtual Display" and "Sunshine Virtual Display
#     Driver", so it would say "Already installed" with MttVDD absent.
#
# Dot-sourcing this file defines functions only.

function Get-MttVddDevice {
    [CmdletBinding()]
    param(
        # Test seam: objects that carry a HardwareID property. Left out, it reads the Display-class
        # devices that are present on this machine.
        [object[]]$Device
    )
    if (-not $PSBoundParameters.ContainsKey('Device')) {
        $Device = @(Get-PnpDevice -Class Display -PresentOnly -ErrorAction SilentlyContinue)
    }
    # -contains is case-insensitive, so Root\MttVDD and ROOT\MTTVDD both match.
    @($Device | Where-Object { $_ -and ($_.HardwareID -contains 'Root\MttVDD') })
}

function Test-MttVddInstalled {
    [CmdletBinding()]
    param([object[]]$Device)
    return (@(Get-MttVddDevice @PSBoundParameters).Count -gt 0)
}
