param(
    [version]$Version = '6.0.4',
    [string]$GameRoot = 'D:\Games\hota\HoMM 3 Complete',
    [string]$PatcherHeaders = 'D:\Games\hota\_PLUGs_\H3PluginWorkshop\vendor\H3API\lib',
    [ValidatePattern('^[A-Za-z0-9._-]+$')]
    [string]$GitHubBranch = 'main',
    [switch]$Test
)

$ErrorActionPreference = 'Stop'
if ($Version.Build -lt 0 -or $Version.Revision -ne -1) { throw 'Use a three-part version.' }
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vc = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars32.bat' | Select-Object -First 1
if (!$vc) { throw 'Visual Studio x86 tools were not found.' }
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework\v4.0.30319\csc.exe'
$out = Join-Path $PSScriptRoot 'bin'
$null = New-Item -ItemType Directory -Force -Path $out
$name = "H3Bind-Setup-$Version.exe"
$versionSource = Join-Path $out 'Version.cs'
Set-Content -LiteralPath $versionSource -Encoding ASCII -Value @"
[assembly: System.Reflection.AssemblyTitle("H3 Artifact Bind Setup")]
[assembly: System.Reflection.AssemblyVersion("$Version.0")]
[assembly: System.Reflection.AssemblyFileVersion("$Version.0")]
static class UpdateChannel
{
    internal const string Feed = "https://raw.githubusercontent.com/Attasik/Attasik-HotA-Plugins/$GitHubBranch/H3_bind/h3-bind-release.txt";
}
"@
Push-Location -LiteralPath $PSScriptRoot
try {
    $compileDll = 'cl /nologo /std:c++17 /W4 /WX /O2 /MT /LD /I "' + $PatcherHeaders +
        '" /Fo:bin\Native.obj H3.ArtifactBindTrace.cpp /link /OUT:bin\H3.ArtifactBindTrace.dll user32.lib'
    cmd.exe /d /c ('call "' + $vc + '" >nul && ' + $compileDll)
    if ($LASTEXITCODE) { throw 'Native plugin build failed.' }

    $argsCommon = @('/nologo', '/platform:x86', '/optimize+', '/codepage:65001',
        '/r:System.Windows.Forms.dll', '/r:System.Drawing.dll', '/r:System.Core.dll',
        '/resource:bin\H3.ArtifactBindTrace.dll,H3.ArtifactBindTrace.dll',
        "/resource:$(Join-Path $GameRoot 'version.dll'),version.dll",
        "/resource:$(Join-Path $GameRoot 'verreal.dll'),verreal.dll",
        'Setup.cs', 'OperationProgress.cs', 'bin\Version.cs')
    & $csc '/target:winexe' "/out:bin\$name" @argsCommon
    if ($LASTEXITCODE) { throw 'Setup build failed.' }

    if ($Test) {
        & $csc '/target:exe' '/define:TEST' '/nowarn:0219,0168' '/out:bin\SetupTests.exe' @argsCommon
        if ($LASTEXITCODE) { throw 'Setup test build failed.' }
        & '.\bin\SetupTests.exe'
        if ($LASTEXITCODE) { throw 'Setup tests failed.' }
        $compileTests = 'cl /nologo /std:c++17 /W4 /O2 /MT /DCOMBO_TEST /I "' + $PatcherHeaders +
            '" /Fo:bin\NativeTests.obj /Fe:bin\ArtifactBindTest.exe H3.ArtifactBindTrace.cpp user32.lib && bin\ArtifactBindTest.exe'
        cmd.exe /d /c ('call "' + $vc + '" >nul && ' + $compileTests)
        if ($LASTEXITCODE) { throw 'Artifact binding regression tests failed.' }
    }
    $hash = (Get-FileHash -LiteralPath (Join-Path $out $name) -Algorithm SHA256).Hash
    Set-Content -LiteralPath (Join-Path $out 'h3-bind-release.txt') -Encoding ASCII -Value @(
        $Version.ToString(), "https://github.com/Attasik/Attasik-HotA-Plugins/releases/download/h3-bind-v$Version/$name", $hash
    )
    Get-Item -LiteralPath (Join-Path $out $name)
}
finally { Pop-Location }
