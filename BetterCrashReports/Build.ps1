$ErrorActionPreference = 'Stop'
$project = $PSScriptRoot
$output = Join-Path $project 'build\Release'
$packages = Join-Path (Split-Path $project) 'sporemods'
$compiler = Join-Path $env:WINDIR 'Microsoft.NET\Framework\v4.0.30319\csc.exe'

# Find msbuild without assuming which edition of vs is installed
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' |
    Select-Object -First 1
if (!$msbuild) { throw 'Visual Studio MSBuild was not found.' }

New-Item -ItemType Directory -Force -Path $output, $packages | Out-Null

# Build the viewer first
# Reporter.rc embeds the exe in the mod dll
$reporter = Join-Path $output 'BetterCrashReportsReporter.exe'
$reporterDirectory = Join-Path $project 'reporter'
$reporterSources = @('Reporter.cs', 'LiveMonitor.cs') | ForEach-Object { Join-Path $reporterDirectory $_ }
& $compiler /nologo /target:winexe /platform:x86 /optimize+ ("/out:$reporter") $reporterSources
if ($LASTEXITCODE) { throw 'Could not build the report viewer.' }

# Spore and the modapi dll use the win 32 build
$dllProject = Join-Path $project 'BetterCrashReports.vcxproj'
& $msbuild $dllProject /m /nr:false /p:Configuration=Release /p:Platform=Win32 /nologo /verbosity:minimal
if ($LASTEXITCODE) { throw 'Could not build the ModAPI DLL.' }

Add-Type -AssemblyName System.IO.Compression.FileSystem
$dll = Join-Path $output 'BetterCrashReports.dll'
$package = Join-Path $packages 'BetterCrashReports.sporemod'

# The installer reads ModInfo.xml and the dll from the root of the archive
# Build it in a temp file so the current package stays intact if packaging fails
# Might be a better way of doing this but it works well enough
$temporary = Join-Path $packages ([Guid]::NewGuid().ToString() + '.tmp')
try {
    $archive = [IO.Compression.ZipFile]::Open($temporary, 'Create')
    try {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive, (Join-Path $project 'packaging\ModInfo.xml'), 'ModInfo.xml')
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $dll, 'BetterCrashReports.dll')
    } finally { $archive.Dispose() }
    Move-Item -LiteralPath $temporary -Destination $package -Force
} finally {
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
}
Write-Output $package
