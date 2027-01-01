<#
.SYNOPSIS
  Installs the plugins you have built yourself (users: take the setup program from the releases page).

.DESCRIPTION
  VST3 goes to  <Common Files>\VST3\Zvelta\<Name>.vst3
  VST2 goes to  <VST2 folder>\Zvelta\<Name>.dll     only if plugin.json says "installVst2": true, or with -Vst2

  A copy at the place of the early versions (...\VST3\<category>\<Name>.vst3, C:\VST\<category>\<Name>.dll) is updated
  there instead, and a second copy in Zvelta is removed. The old version is kept in Documents\Zvelta\Replaced\<date>\.
  Asks for administrator rights only if a folder needs them. Close your DAW first, rescan afterwards.

.PARAMETER Only
  Plugin names, separated by commas. Default: everything that is built.
.PARAMETER Vst2
  Install the VST2 version of every selected plugin too.
.PARAMETER Vst3Dir
  Another VST3 folder; the plugins go to its subfolder Zvelta.
.PARAMETER Vst2Dir
  Another VST2 folder; here too the plugins go to its subfolder Zvelta. Default, as in the setup program: the registered
  VST2 folder of this computer, otherwise C:\Program Files\VstPlugins. If you give a folder, no other one is looked at.
.PARAMETER Build
  The build folder. The newer one of dist\ and out\ is taken for each plugin.

.EXAMPLE
  .\scripts\install.ps1
  .\scripts\install.ps1 -Only Octopussy
  .\scripts\install.ps1 -Only Prism,LBass -Vst3Dir D:\Test\VST3 -Vst2Dir D:\Test\VST2 -BackupDir D:\Test\Old
#>
param(
    [string[]]$Only,
    [switch]$Vst2,
    [string]$Build = (Join-Path (Split-Path $PSScriptRoot) 'build'),
    [string]$Vst3Dir = (Join-Path $env:CommonProgramW6432 'VST3'),
    [string]$Vst2Dir,
    [string]$BackupDir = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Zvelta\Replaced'),
    [switch]$Elevated       # internal: this is the window with administrator rights
)
$ErrorActionPreference = 'Stop'
$passOn = @{ BackupDir = $BackupDir }       # for the window with administrator rights: it may belong to another user
foreach ($k in 'Build', 'Vst3Dir', 'Vst2Dir') { if ($PSBoundParameters[$k]) { $passOn[$k] = $PSBoundParameters[$k] } }
foreach ($k in @($passOn.Keys)) {
    $passOn[$k] = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($passOn[$k])
    Set-Variable $k $passOn[$k]
}
$earlyVst2 = 'C:\VST'
if ($Vst2Dir) { $earlyVst2 = $Vst2Dir }
else {
    $shared = (Get-ItemProperty 'HKLM:\Software\VST' -ErrorAction SilentlyContinue).VSTPluginsPath
    $Vst2Dir = if ($shared) { $shared } else { Join-Path $env:ProgramW6432 'VstPlugins' }
}
if ((Split-Path $Vst2Dir -Leaf) -ne 'Zvelta') { $Vst2Dir = Join-Path $Vst2Dir 'Zvelta' }
$arch = 'x86_64-win'
$Only = @($Only -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })     # (powershell -File passes "a,b" as one text)

function Test-Writable($dir) {
    while (-not (Test-Path -LiteralPath $dir)) { $dir = Split-Path $dir; if (-not $dir) { return $false } }
    $probe = Join-Path $dir ([guid]::NewGuid())
    try { [IO.File]::WriteAllText($probe, ''); [IO.File]::Delete($probe); return $true } catch { return $false }
}

function Test-InUse($file) {
    if (-not (Test-Path -LiteralPath $file)) { return $false }
    try { [IO.File]::Open($file, 'Open', 'ReadWrite', 'None').Close(); return $false } catch { return $true }
}

# What to do: one entry per file, with the bundle folder (VST3) or the file itself (VST2) as the thing to back up.
function Get-Plan {
    $plugins = Get-ChildItem -LiteralPath (Join-Path (Split-Path $PSScriptRoot) 'plugins') -Directory |
        ForEach-Object { Join-Path $_.FullName 'plugin.json' } | Where-Object { Test-Path -LiteralPath $_ } |
        ForEach-Object { Get-Content -Raw -Encoding UTF8 -LiteralPath $_ | ConvertFrom-Json }
    foreach ($name in $Only) {
        if ($plugins.name -notcontains $name) { throw "There is no plugin '$name'. There are: $($plugins.name -join ', ')." }
    }
    foreach ($p in $plugins) {
        if ($Only -and $Only -notcontains $p.name) { continue }
        $n = $p.name
        $kinds = @(@{ Kind = 'VST3'; Early = $Vst3Dir; Root = (Join-Path $Vst3Dir 'Zvelta'); Item = "$n.vst3"; File = "Contents\$arch\$n.vst3"; From = "dist\VST3\$n.vst3", "out\$n\vst3\$n.vst3" })
        if ($Vst2 -or $p.installVst2) {
            $kinds += @{ Kind = 'VST2'; Early = $earlyVst2; Root = $Vst2Dir; Item = "$n.dll"; File = ''; From = "dist\VST2\$n.dll", "out\$n\vst2\$n.dll" }
        }
        foreach ($k in $kinds) {
            $source = $k.From | ForEach-Object { [IO.Path]::Combine($Build, $_, $k.File) } | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
                ForEach-Object { Get-Item -LiteralPath $_ } | Sort-Object LastWriteTime -Descending | Select-Object -First 1
            $early = [IO.Path]::Combine($k.Early, $p.category, $k.Item)
            $item = Join-Path $k.Root $k.Item
            $twin = $null
            if (Test-Path -LiteralPath ([IO.Path]::Combine($early, $k.File))) {
                if (Test-Path -LiteralPath $item) { $twin = $item }     # the DAW would find the plugin twice
                $item = $early
            }
            [pscustomobject]@{ Name = $n; Kind = $k.Kind; Source = $source; Item = $item; Target = [IO.Path]::Combine($item, $k.File)
                Twin = $twin; TwinFile = $(if ($twin) { [IO.Path]::Combine($twin, $k.File) }) }
        }
    }
}

function Install-Plugins {
    $plan = @(Get-Plan)
    $missing = @($plan | Where-Object { -not $_.Source })
    if ($missing) {
        $text = ($missing | ForEach-Object { "$($_.Name) ($($_.Kind))" }) -join ', '
        if ($Only -or $missing.Count -eq $plan.Count) { throw "Not built: $text. Build first: cmake --build $Build" }
        Write-Host "Not built, skipped: $text" -ForegroundColor Yellow
        $plan = @($plan | Where-Object { $_.Source })
    }
    if (-not $Elevated -and ($plan | Where-Object { -not (Test-Writable (Split-Path $_.Item)) -or ($_.Twin -and -not (Test-Writable (Split-Path $_.Twin))) })) {
        Write-Host 'The plugin folders need administrator rights, Windows asks for them now.'
        if ($Only) { $passOn.Only = $Only -join ',' }
        $line = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Elevated"
        foreach ($k in $passOn.Keys) { $line += " -$k `"$($passOn[$k] -replace '\\$', '\\')`"" }
        if ($Vst2) { $line += ' -Vst2' }
        $code = (Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList $line).ExitCode
        if ($code) { throw 'The installation failed, see the other window.' }
        Write-Host 'Installed. Let your DAW scan for plugins again.'
        return
    }
    $busy = @(@($plan.Target) + @($plan.TwinFile) | Where-Object { $_ -and (Test-InUse $_) })
    if ($busy) { throw "In use, close your DAW first (nothing was changed):`n  $($busy -join "`n  ")" }

    $backup = Join-Path $BackupDir (Get-Date -Format 'yyyyMMdd-HHmmss')
    $kept = 0
    foreach ($p in $plan) {
        foreach ($old in $p.Item, $p.Twin) {
            if (-not $old -or -not (Test-Path -LiteralPath $old)) { continue }
            # copy, not move: works across drives, and a failure leaves the old one
            $dir = Join-Path $backup $(if ($old -eq $p.Twin) { "$($p.Kind) second copy" } else { $p.Kind })
            [void][IO.Directory]::CreateDirectory($dir)
            Copy-Item -LiteralPath $old -Destination $dir -Recurse -Force
            $kept++
        }
        if ($p.Twin) { Remove-Item -LiteralPath $p.Twin -Recurse -Force }
        [void][IO.Directory]::CreateDirectory((Split-Path $p.Target))
        Copy-Item -LiteralPath $p.Source.FullName -Destination $p.Target -Force
        Write-Host ("{0,-12} {1}  {2}" -f $p.Name, $p.Kind, $p.Item)
    }
    Write-Host "$($plan.Count) installed."
    if ($kept) { Write-Host "$kept previous versions are in $backup" }
    if (-not $Elevated) { Write-Host 'Let your DAW scan for plugins again.' }
}

$code = 0
try { Install-Plugins } catch { Write-Host "$_" -ForegroundColor Red; $code = 1 }
if ($Elevated) { Write-Host 'Press Enter to close'; [void][Console]::ReadLine() }
exit $code
