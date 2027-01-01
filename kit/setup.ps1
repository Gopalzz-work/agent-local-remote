<#
.SYNOPSIS
Makes this Windows PC a Target of Agent Local Remote.

.DESCRIPTION
Run it in PowerShell as administrator:
  powershell -ExecutionPolicy Bypass -File setup.ps1

It needs no internet. It installs the Target Tool as a service in "Program Files\alr", permits the port in
the firewall for the local network only, and asks for the Tools Password.
A second run repairs or updates the installation. It keeps the access list, the Tools Password, the port
and the account.

Commands and operations on files use the account of the person who runs this script, with administrator rights.
- The person is logged in: commands run in that session. A locked or disconnected session is correct too.
- The person is not logged in: commands run in the background, in the same account. Network drives and
  some saved passwords are not available there, and no window is visible.
- Windows refuses that logon: the command fails with an error. It never runs in another account.

.PARAMETER Port
The TCP port. The default is 47820.

.PARAMETER Account
Another account for the commands, for example PC\name. It must be an administrator, or the commands have no
administrator rights.

.PARAMETER NewPassword
Asks for a new Tools Password. Controllers that have access keep it.

.PARAMETER Remove
Deletes everything that the setup made: the service, the program, all settings and the firewall rule. The last
Controller does the same with "alr remove". For that, the setup puts a copy of this script beside the program.

.PARAMETER DelaySeconds
Only for the Target Tool. The removal waits for this time, and an error goes to the file remove.log in
"Program Files\alr".
#>
[CmdletBinding(DefaultParameterSetName = 'Install')]
param(
    [Parameter(ParameterSetName = 'Install')][ValidateRange(1, 65535)][int]$Port,
    [Parameter(ParameterSetName = 'Install')][string]$Account,
    [Parameter(ParameterSetName = 'Install')][switch]$NewPassword,
    [Parameter(ParameterSetName = 'Remove', Mandatory = $true)][switch]$Remove,
    [Parameter(ParameterSetName = 'Remove')][ValidateRange(0, 60)][int]$DelaySeconds
)

Set-StrictMode -Version 2
$ErrorActionPreference = 'Stop'

# A program that PowerShell 7 started gives its module path to this script. Windows PowerShell cannot load those modules.
# The path of the PC also has no folder that a normal user can change.
if ($PSVersionTable.PSVersion.Major -lt 6) {
    $env:PSModulePath = [Environment]::GetEnvironmentVariable('PSModulePath', 'Machine')
}

$ServiceName = 'alr'
$RuleName = 'alr-target'
$DefaultPort = 47820
# Only the system and the administrators can change the programs. Users can start them, because the first
# process of each command runs in the account of the person.
$ProgramRights = 'D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)'
# The state folder has the key and the access list. Other users cannot read it.
$StateRights = 'D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)'

function Assert-System {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal $identity
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Administrator rights are necessary. Right-click PowerShell, select "Run as administrator", and run this command again.'
    }
    if (-not [Environment]::Is64BitProcess) {
        throw 'Run this script in the 64-bit PowerShell. A 32-bit Windows is not supported.'
    }
    if ([Environment]::OSVersion.Version.Build -lt 17763) {
        throw 'Windows 10 version 1809 or later is necessary.'
    }
}

function Get-AccountSid([string]$Name) {
    if (-not $Name) { return [Security.Principal.WindowsIdentity]::GetCurrent().User.Value }
    try {
        return (New-Object Security.Principal.NTAccount $Name).Translate([Security.Principal.SecurityIdentifier]).Value
    } catch {
        throw "The account $Name does not exist."
    }
}

function New-ServiceCommand([string]$Program, [int]$Port, [string]$Sid) {
    '"{0}" service --port {1} --account {2}' -f $Program, $Port, $Sid
}

# The settings of an old installation. Port 0 and an empty account: there is none.
function Read-ServiceCommand([string]$Text) {
    $settings = @{ Port = 0; Sid = '' }
    if ($Text -match ' --port (\d{1,5})( |$)') { $settings.Port = [int]$Matches[1] }
    if ($Text -match ' --account (S-[0-9-]+)( |$)') { $settings.Sid = $Matches[1] }
    $settings
}

function Get-ProgramVersion([string]$Program) {
    $text = & $Program --version
    if ($LASTEXITCODE -ne 0 -or "$text" -notmatch '^alr-target (\d+\.\d+\.\d+)$') {
        throw "The program $Program does not work on this PC."
    }
    [version]$Matches[1]
}

# Removes all special rights of the content, so that only the rights of the folder count. <Except> is the
# name of a folder in it that has its own rights.
function Set-FolderRights([string]$Folder, [string]$Rights, [string]$Except) {
    $access = [Security.AccessControl.AccessControlSections]::Access
    $security = New-Object Security.AccessControl.DirectorySecurity
    $security.SetSecurityDescriptorSddlForm($Rights, $access)
    (New-Object IO.DirectoryInfo $Folder).SetAccessControl($security)
    $items = @(Get-ChildItem -LiteralPath $Folder -Force | Where-Object { $_.Name -ne $Except })
    $items += @($items | Where-Object { $_.PSIsContainer } | Get-ChildItem -Recurse -Force)
    foreach ($item in $items) {
        $inherited = if ($item.PSIsContainer) { New-Object Security.AccessControl.DirectorySecurity }
                     else { New-Object Security.AccessControl.FileSecurity }
        $inherited.SetSecurityDescriptorSddlForm('D:AI', $access)
        $item.SetAccessControl($inherited)
    }
}

# Windows permits a new name for a program that runs, but no change. A Job can still use the old program.
function Install-Program([string]$Source, [string]$Folder) {
    $program = Join-Path $Folder 'alr-target.exe'
    $new = Join-Path $Folder 'alr-target.new.exe'
    Copy-Item -LiteralPath $Source -Destination $new -Force
    Unblock-File -LiteralPath $new
    $version = Get-ProgramVersion $new
    if (Test-Path -LiteralPath $program) {
        $installed = $null
        try { $installed = Get-ProgramVersion $program } catch { Write-Host 'The installed program is damaged. Setup replaces it.' }
        if ($installed -and $installed -gt $version) {
            Remove-Item -LiteralPath $new
            Write-Host "The installed version $installed is newer than the version $version of this Setup Kit, so it stays."
            return $program
        }
        $old = Join-Path $Folder ('alr-target.old-{0}.exe' -f [guid]::NewGuid().ToString('N'))
        Move-Item -LiteralPath $program -Destination $old
        try { Move-Item -LiteralPath $new -Destination $program }
        catch { Move-Item -LiteralPath $old -Destination $program; throw }
    } else {
        Move-Item -LiteralPath $new -Destination $program
    }
    foreach ($old in @(Get-ChildItem -LiteralPath $Folder -Filter 'alr-target.old-*.exe')) {
        # A program that still runs stays. The next setup deletes it.
        try { [IO.File]::Delete($old.FullName) } catch { Write-Verbose "$($old.Name) is in use." }
    }
    $program
}

function Set-ToolsPassword([string]$Program) {
    for ($try = 1; $try -le 3; $try++) {
        & $Program password | Out-Host
        if ($LASTEXITCODE -eq 0) { return }
    }
    throw 'The Tools Password is not set. Run the setup again.'
}

function Set-AlrService([string]$Command) {
    if (Get-Service -Name $ServiceName -ErrorAction SilentlyContinue) {
        $service = Get-CimInstance Win32_Service -Filter "Name='$ServiceName'"
        $result = Invoke-CimMethod -InputObject $service -MethodName Change -Arguments @{ PathName = $Command; StartMode = 'Automatic' }
        if ($result.ReturnValue -ne 0) { throw "Windows cannot change the service (error $($result.ReturnValue))." }
    } else {
        New-Service -Name $ServiceName -BinaryPathName $Command -DisplayName 'Agent Local Remote Target Tool' `
            -Description 'Runs the commands of the Controllers that have access to this PC.' -StartupType Automatic | Out-Null
    }
    # Windows starts it again after an error.
    & sc.exe failure $ServiceName reset= 86400 actions= restart/5000/restart/5000/restart/60000 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Windows cannot set the restart of the service.' }
    & sc.exe failureflag $ServiceName 1 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Windows cannot set the restart of the service.' }
}

function Set-FirewallRule([string]$Program, [int]$Port) {
    Get-NetFirewallRule -Name $RuleName -ErrorAction SilentlyContinue | Remove-NetFirewallRule
    New-NetFirewallRule -Name $RuleName -DisplayName 'Agent Local Remote (local network only)' -Direction Inbound `
        -Action Allow -Profile Any -Protocol TCP -LocalPort $Port -Program $Program -RemoteAddress LocalSubnet | Out-Null
}

# The IPv4 addresses of this PC. The first ones have a router, so they are usually the correct ones.
function Get-LocalAddress {
    $found = foreach ($card in [Net.NetworkInformation.NetworkInterface]::GetAllNetworkInterfaces()) {
        if ($card.OperationalStatus -ne 'Up' -or $card.NetworkInterfaceType -eq 'Loopback') { continue }
        $properties = $card.GetIPProperties()
        $router = @($properties.GatewayAddresses | Where-Object { $_.Address.AddressFamily -eq 'InterNetwork' }).Count -gt 0
        foreach ($entry in $properties.UnicastAddresses) {
            $address = $entry.Address
            if ($address.AddressFamily -eq 'InterNetwork' -and -not $address.ToString().StartsWith('169.254.')) {
                New-Object psobject -Property @{ Address = $address.ToString(); Order = if ($router) { 0 } else { 1 } }
            }
        }
    }
    @($found | Sort-Object Order, Address | ForEach-Object { $_.Address })
}

# The program compares the key of the Target Tool that answers with the key in the state folder, as on Linux. So another
# program on the port is an error.
function Test-Target([string]$Program, [string]$State, [string]$Address, [int]$Port, [int]$Tries) {
    # With 'Stop', Windows PowerShell stops at the first text on the standard error of a program.
    $ErrorActionPreference = 'Continue'
    for ($try = 1; ; $try++) {
        $text = & $Program check --state $State --address $Address --port $Port 2>&1
        if ($LASTEXITCODE -eq 0) { return }
        if ($try -ge $Tries) { throw "Test failed on ${Address}:${Port}: $("$text" -replace '^error: ')" }
        Start-Sleep -Seconds 1
    }
}

function Start-Alr([string]$State) {
    try {
        Start-Service -Name $ServiceName
    } catch {
        $log = Join-Path $State 'service.log'
        if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log | Write-Host }
        throw "The service does not start: $($_.Exception.Message)"
    }
}

# With the password of another administrator, the commands would run in that account.
function Show-Account([string]$Sid) {
    $name = $Sid
    try { $name = (New-Object Security.Principal.SecurityIdentifier $Sid).Translate([Security.Principal.NTAccount]).Value }
    catch { Write-Warning "The account $Sid does not exist now. Run the setup again with -Account." }
    Write-Host "Commands run in the account $name."
    $session = (Get-Process -Id $PID).SessionId
    $desktops = @(Get-CimInstance Win32_Process -Filter "Name='explorer.exe' AND SessionId=$session")
    $people = @($desktops | ForEach-Object { (Invoke-CimMethod -InputObject $_ -MethodName GetOwnerSid).Sid })
    if ($people.Count -gt 0 -and $people -notcontains $Sid) {
        Write-Warning 'This is not the account that is logged in now. To change it, run the setup again with -Account.'
    }
}

function Show-Result([string]$Program, [string]$State, [int]$Port) {
    $suffix = if ($Port -eq $DefaultPort) { '' } else { ":$Port" }
    $addresses = @(Get-LocalAddress)
    Test-Target $Program $State '127.0.0.1' $Port 15
    foreach ($address in $addresses) { Test-Target $Program $State $address $Port 3 }
    # A program can answer for a moment and then stop.
    if ((Get-Service -Name $ServiceName).Status -ne 'Running') { throw "The service stopped. See the file $(Join-Path $State 'service.log')." }
    Write-Host "Test passed: the Target Tool answers on port $Port."
    if ($addresses.Count -eq 0) {
        Write-Warning 'This PC has no network address now. Connect it to the local network.'
        return
    }
    Write-Host ''
    Write-Host 'This PC is ready. IP address:'
    foreach ($address in $addresses) { Write-Host "  $address$suffix" }
    Write-Host "On the Controller: alr connect $($addresses[0])$suffix"
}

function Install-Alr([int]$Port, [string]$Account, [bool]$NewPassword) {
    Assert-System
    $source = Join-Path $PSScriptRoot 'windows-x64\alr-target.exe'
    if (-not (Test-Path -LiteralPath $source)) { throw "This Setup Kit has no program for Windows: $source" }
    $folder = Join-Path $env:ProgramFiles 'alr'
    $state = Join-Path $folder 'state'
    $old = Get-CimInstance Win32_Service -Filter "Name='$ServiceName'"
    $settings = Read-ServiceCommand $(if ($old) { $old.PathName } else { '' })
    if ($Port -eq 0) { $Port = if ($settings.Port) { $settings.Port } else { $DefaultPort } }
    $sid = if ($settings.Sid -and -not $Account) { $settings.Sid } else { Get-AccountSid $Account }

    if ($old) { Stop-Service -Name $ServiceName -Force }
    New-Item -ItemType Directory -Path $state -Force | Out-Null
    # Other users must not read the key at any time, so the state folder is first.
    Set-FolderRights $state $StateRights
    Set-FolderRights $folder $ProgramRights 'state'
    $program = @(Install-Program $source $folder)[-1]
    # "alr remove" uses this copy.
    $copy = Join-Path $folder 'setup.ps1'
    if ($PSCommandPath -ne $copy) { Copy-Item -LiteralPath $PSCommandPath -Destination $copy -Force }
    Unblock-File -LiteralPath $copy
    if ($NewPassword -or -not (Test-Path -LiteralPath (Join-Path $state 'tools_password'))) { Set-ToolsPassword $program }
    Set-AlrService (New-ServiceCommand $program $Port $sid)
    Set-FirewallRule $program $Port
    Start-Alr $state
    Show-Account $sid
    Show-Result $program $state $Port
}

# The processes that use the program: the holders of the Jobs. Each Job stops together with its holder.
function Stop-ProgramProcess([string]$Folder) {
    $prefix = $Folder + '\'
    Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase) } |
        Stop-Process -Force -ErrorAction SilentlyContinue
}

# Windows can keep a file of a process for a short time after its end.
function Remove-Folder([string]$Folder) {
    for ($try = 1; Test-Path -LiteralPath $Folder; $try++) {
        try { Remove-Item -LiteralPath $Folder -Recurse -Force }
        catch {
            if ($try -ge 40) { throw "The folder $Folder cannot be deleted: $($_.Exception.Message)" }
            Stop-ProgramProcess $Folder
            Start-Sleep -Milliseconds 500
        }
    }
}

function Uninstall-Alr {
    Assert-System
    $folder = Join-Path $env:ProgramFiles 'alr'
    $service = Get-CimInstance Win32_Service -Filter "Name='$ServiceName'"
    if (-not $service -and -not (Test-Path -LiteralPath $folder)) {
        Write-Host 'The Target Tool is not installed on this PC.'
        return
    }
    if ($service) {
        Stop-Service -Name $ServiceName -Force
        $result = Invoke-CimMethod -InputObject $service -MethodName Delete
        if ($result.ReturnValue -ne 0) { throw "Windows cannot delete the service (error $($result.ReturnValue))." }
    }
    Get-NetFirewallRule -Name $RuleName -ErrorAction SilentlyContinue | Remove-NetFirewallRule
    Stop-ProgramProcess $folder
    Remove-Folder $folder
    Write-Host 'The Target Tool is removed. The service, the program, the settings and the firewall rule are deleted.'
}

# The tests load the functions with ". setup.ps1" and install nothing.
if ($MyInvocation.InvocationName -ne '.') {
    try {
        if ($Remove) {
            Start-Sleep -Seconds $DelaySeconds
            Uninstall-Alr
        } else {
            Install-Alr -Port $Port -Account $Account -NewPassword $NewPassword.IsPresent
        }
    } catch {
        [Console]::Error.WriteLine("error: $($_.Exception.Message)")
        # The Target Tool starts the removal with no window, so nobody can read the line above.
        $folder = Join-Path $env:ProgramFiles 'alr'
        if ($DelaySeconds -and (Test-Path -LiteralPath $folder)) {
            "error: $($_.Exception.Message)" | Out-File (Join-Path $folder 'remove.log')
        }
        exit 1
    }
    exit 0
}
