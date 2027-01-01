# Replay tools/native-menu-navigation-input.txt on an isolated profile, or
# validate an existing EDF_STYLE_TRACE log without starting the game.
[CmdletBinding(DefaultParameterSetName='Run')]
param(
  [Parameter(Mandatory, ParameterSetName='Run')][string]$GameData,
  [Parameter(ParameterSetName='Run')][string]$Executable='out/build/win-amd64-release/edf2027.exe',
  [Parameter(ParameterSetName='Run')][ValidateSet(720,1080)][int]$Height=720,
  [Parameter(Mandatory, ParameterSetName='Check')][string]$Log
)
$ErrorActionPreference = 'Stop'

if ($PSCmdlet.ParameterSetName -eq 'Run') {
  $root = Join-Path (Split-Path $PSScriptRoot -Parent) ('out/native-bridge-run/menu-' + [guid]::NewGuid().ToString('N'))
  $null = New-Item -ItemType Directory -Path $root -Force
  $script = Join-Path $root 'exit.cfg'
  Set-Content -LiteralPath $script -Encoding ascii -Value @('console close','wait 150s','quit')
  $width = [int]($Height * 16 / 9)
  $argsForGame = @('--edf_kbm=false', '--edf_wing_diver=false', '--edf_wing_trace=true',
                    "--window_width=$width", "--window_height=$Height", ('--edf_exec="' + $script + '"'))
  $envForGame = @{
    LOCALAPPDATA=$root
    EDF_STYLE_TRACE='1'
    EDF_AUTOMATED_TEST='1'
    EDF_TEST_INVITE_CHANNEL=$null
    EDF_COOP_PAGE=$null
    EDF_COOP_HOST=$null
    EDF_COOP_JOIN=$null
    EDF_COOP_RELAY=$null
  }
  $previous = @{}
  try {
    foreach ($key in $envForGame.Keys) {
      $previous[$key] = [Environment]::GetEnvironmentVariable($key)
      [Environment]::SetEnvironmentVariable($key, $envForGame[$key])
    }
    $run = & (Join-Path $PSScriptRoot 'start-native-binding-validation.ps1') `
      -GameData $GameData -Executable $Executable -Renderer native `
      -InputScript 'tools/native-menu-navigation-input.txt' -ExtraArgs $argsForGame `
      -RenderWidth $width -RenderHeight $Height
  } finally {
    foreach ($key in $previous.Keys) {
      [Environment]::SetEnvironmentVariable($key, $previous[$key])
    }
  }
  $Log = $run.Log
  Write-Host "Checking game process $($run.Id) at ${Height}p. Log at $Log"
  $game = Get-Process -Id $run.Id
  if (-not $game.WaitForExit(240000)) {
    throw "The validation process did not exit after four minutes. Check the game log at $Log"
  }
  if ($game.ExitCode -ne 0) { throw "Game exited with code $($game.ExitCode). Check $Log" }
}

# The next populated weapon category depends on the installed weapon catalog.
# Check each transition in order and require the original equipment at launch.
$checkpoints = @(
  'Scripted pad: \d+ events, clock=game',
  '-> Main Menu 0/4',
  'Native menu: PlayerNumSelect initialized',
  'Native menu: Operations',
  'Native menu: Graphics',
  'Native menu: Operations',
  'Native menu: Map Lab',
  'Native menu: Operations',
  'Native menu: Select Mode',
  'Native menu: Select Class',
  'Native menu: Wing Diver Equipment',
  'Native menu: Short Range',
  'Native menu: Change Weapon',
  'Native menu: (Laser|Explosive)',
  'Native menu: Wing Diver Equipment',
  'Native menu: Select Class',
  'Native menu: Select Mode',
  '-> EDF Headquarters 0/5',
  '-> EDF Headquarters 1/5',
  '-> Equipment Selection 0/3',
  '-> EDF Headquarters 1/5',
  '-> Mission Selection 0/1',
  '-> EDF Headquarters 0/5',
  '-> Mission Selection 0/1',
  '-> Select Difficulty 1/5',
  'Wing equipment: seat=0 Rapier .* / E1 Plasma Launcher ',
  'Wing Diver: deployed on seat 0 ',
  '-> Pause 0/4'
)
$next = 0
foreach ($line in [IO.File]::ReadLines((Resolve-Path -LiteralPath $Log).Path)) {
  if ($line -match '\[critical\]|game clock falls back to wall time') { throw "Invalid run. Check $Log" }
  if ($next -lt $checkpoints.Count -and $line -match $checkpoints[$next]) { $next++ }
}
if ($next -ne $checkpoints.Count) {
  throw "Passed $next checkpoints. Missing '$($checkpoints[$next])' in $Log"
}
Write-Output "Passed all $next native menu checkpoints."
