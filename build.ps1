$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "Visual Studio Build Tools가 없습니다. C++ 빌드 도구를 먼저 설치해야 합니다."
}

$msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find "MSBuild\**\Bin\MSBuild.exe" | Select-Object -First 1
if (-not $msbuild) {
    throw "MSBuild를 찾지 못했습니다. C++ 워크로드가 설치됐는지 확인해야 합니다."
}

& $msbuild (Join-Path $root "keybst.sln") /p:Configuration=Release /p:Platform=x64 /m /v:minimal
exit $LASTEXITCODE
