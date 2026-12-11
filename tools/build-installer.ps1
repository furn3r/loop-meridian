param(
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$BankDirectory,
    [Parameter(Mandatory)][string]$Destination,
    [string]$DrumMidiArchive
)

$ErrorActionPreference = 'Stop'
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$bank = (Resolve-Path -LiteralPath $BankDirectory).Path
$project = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$setup = Join-Path $PSScriptRoot 'setup'
$destinationPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
$desktop = Join-Path $build 'VTaktDesktop_artefacts/Release/Loop Meridian.exe'
$bundle = Join-Path $build 'VTakt_artefacts/Release/VST3/Loop Meridian Bridge.vst3'
$plugin = Join-Path $bundle 'Contents/x86_64-win/Loop Meridian Bridge.vst3'
$info = Join-Path $bundle 'Contents/Resources/moduleinfo.json'
$version = (Get-Item -LiteralPath $desktop).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$' -or
    (Get-Item -LiteralPath $plugin).VersionInfo.ProductVersion -ne $version) {
    throw 'Build the application and bridge together before creating the installer.'
}
$moduleInfo = Get-Content -LiteralPath $info -Raw
foreach ($cid in @('ABCDEF019182FAEB5674616B56746B31','ABCDEF011234ABCD5674616B56746B31')) {
    if (!$moduleInfo.Contains($cid)) { throw ("The VST3 class ID changed: " + $cid) }
}
$cacheBuilder = Join-Path $build 'vtakt_checks.exe'
if (Test-Path -LiteralPath $cacheBuilder -PathType Leaf) {
    & $cacheBuilder --ensure-bank-cache $bank
    if ($LASTEXITCODE) { throw 'Starter bank feature cache generation failed.' }
}

$framework = Join-Path $env:SystemRoot 'Microsoft.NET/Framework64/v4.0.30319'
$compiler = Join-Path $framework 'csc.exe'
$cscArguments = @('/nologo','/target:winexe','/platform:x64','/optimize+','/codepage:65001','/langversion:5',
    "/win32manifest:$(Join-Path $setup 'LoopMeridianSetup.manifest')",
    "/win32icon:$(Join-Path $project 'assets/LoopMeridian.ico')",
    "/resource:$(Join-Path $project 'assets/LoopMeridianIcon.png'),LoopMeridian.Icon")
foreach ($reference in @('System.Windows.Forms.dll','System.Web.Extensions.dll','System.IO.Compression.dll',
    'Microsoft.CSharp.dll','WPF/WindowsBase.dll','WPF/PresentationCore.dll','WPF/PresentationFramework.dll',
    'WPF/System.Xaml.dll')) {
    $path = Join-Path $framework $reference
    if (!(Test-Path -LiteralPath $path)) { $path = Join-Path $framework (Split-Path -Leaf $reference) }
    $cscArguments += "/reference:$path"
}

$scratch = Join-Path $build ('installer-' + $version)
New-Item -ItemType Directory -Force -Path $scratch, (Split-Path -Parent $destinationPath) | Out-Null
if (!$DrumMidiArchive) {
    $preferred = 'F:/Loop Meridian/Downloads/groove-v1.0.0-midionly.zip'
    $DrumMidiArchive = if (Test-Path -LiteralPath $preferred -PathType Leaf) { $preferred } else {
        Join-Path $scratch 'groove-v1.0.0-midionly.zip'
    }
    if (!(Test-Path -LiteralPath $DrumMidiArchive -PathType Leaf)) {
        Invoke-WebRequest -Uri 'https://storage.googleapis.com/magentadata/datasets/groove/groove-v1.0.0-midionly.zip' -OutFile $DrumMidiArchive
    }
}
$assemblyVersion = Join-Path $scratch 'Version.cs'
[IO.File]::WriteAllText($assemblyVersion,
    "using System.Reflection;`n[assembly: AssemblyVersion(""$version.0"")]`n[assembly: AssemblyFileVersion(""$version.0"")]")
$sources = @((Join-Path $setup 'InstallEngine.cs'),(Join-Path $setup 'SetupWindow.cs'),$assemblyVersion)
$maintenance = Join-Path $scratch 'Loop Meridian Maintenance.exe'
& $compiler @cscArguments "/out:$maintenance" @sources
if ($LASTEXITCODE) { throw 'Maintenance executable compilation failed.' }

$payload = Join-Path $scratch 'payload.zip'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$stream = [IO.File]::Open($payload, [IO.FileMode]::Create)
$zip = [IO.Compression.ZipArchive]::new($stream, [IO.Compression.ZipArchiveMode]::Create)
function Add-PayloadFile([string]$Source, [string]$Name) {
    if (!(Test-Path -LiteralPath $Source -PathType Leaf)) { throw ("Missing release file: " + $Source) }
    [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $Source, $Name) | Out-Null
}
function Add-PayloadStream([IO.Stream]$Source, [string]$Name) {
    $target = $zip.CreateEntry($Name).Open()
    try { $Source.CopyTo($target) } finally { $target.Dispose() }
}
function Add-DrumMidiBank([string]$Archive) {
    if ((Get-FileHash -LiteralPath $Archive).Hash -ne '651cbc524ffb891be1a3e46d89dc82a1cecb09a57c748c7b45b844c4841dcc1e') {
        throw 'Groove MIDI archive does not match the published SHA-256.'
    }
    $genres = @{afrobeat='Afrobeat';afrocuban='Afro-Cuban';blues='Blues';country='Country';dance='Dance';funk='Funk';
        gospel='Gospel';highlife='Highlife';hiphop='Hip Hop';jazz='Jazz';latin='Latin';middleeastern='Middle Eastern';
        neworleans='New Orleans';pop='Pop';punk='Punk';reggae='Reggae';rock='Rock';soul='Soul'}
    $dest = 'app/Bank/MIDI/Groove MIDI Dataset'
    $data = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Archive).Path)
    try {
        $reader = [IO.StreamReader]::new($data.GetEntry('groove/info.csv').Open())
        try { $performances = $reader.ReadToEnd() | ConvertFrom-Csv } finally { $reader.Dispose() }
        $track = 0
        $mapping = foreach ($performance in $performances) {
            $genre = $genres[($performance.style -split '/')[0]]
            $clip = $performance.midi_filename
            if (!$genre -or $clip -notmatch '^drummer\d+/[A-Za-z0-9_-]+/[A-Za-z0-9_-]+\.mid$') { throw ('Unexpected Groove MIDI row: ' + $clip) }
            $recording = $data.GetEntry('groove/' + $clip)
            if (!$recording -or $recording.Length -lt 14) { throw ('Missing MIDI recording: ' + $clip) }
            $track++
            $part = if ($performance.beat_type -eq 'fill') { 'Fill' } else { 'Groove' }
            if ($performance.time_signature -notmatch '^\d{1,2}-\d{1,2}$' -or $performance.bpm -notmatch '^\d{2,3}$') {
                throw ('Unexpected Groove MIDI timing metadata: ' + $clip)
            }
            $name = '{0}/{0} {1} {2:0000} - {3} BPM meter {4}.mid' -f $genre, $part, $track, $performance.bpm, $performance.time_signature
            $source = $recording.Open()
            try { Add-PayloadStream $source ($dest + '/' + $name) } finally { $source.Dispose() }
            [pscustomobject]@{ File = $name; Source = $clip; Meter = $performance.time_signature; BPM = $performance.bpm }
        }
        if ($track -ne 1150) { throw "Groove MIDI bank is incomplete ($track recordings)." }
        $source = $data.GetEntry('groove/LICENSE').Open()
        try { Add-PayloadStream $source ($dest + '/LICENSE.txt') } finally { $source.Dispose() }
        $mappingPath = Join-Path $scratch 'Groove MIDI source files.csv'
        $mapping | Export-Csv -LiteralPath $mappingPath -NoTypeInformation -Encoding UTF8
        Add-PayloadFile $mappingPath ($dest + '/Source files.csv')
        Add-PayloadFile (Join-Path $setup 'Groove MIDI ATTRIBUTION.txt') ($dest + '/ATTRIBUTION.txt')
    } finally { $data.Dispose() }
}
try {
    Add-PayloadFile $desktop 'app/Loop Meridian.exe'
    Add-PayloadFile $maintenance 'app/Loop Meridian Maintenance.exe'
    Add-PayloadFile $plugin 'bridge/Contents/x86_64-win/Loop Meridian Bridge.vst3'
    Add-PayloadFile $info 'bridge/Contents/Resources/moduleinfo.json'
    Add-PayloadFile (Join-Path $project 'docs/GETTING_STARTED.md') 'app/Getting Started.md'
    Add-PayloadFile (Join-Path $project 'LICENSE') 'app/Licenses/AGPL-3.0.txt'
    Add-PayloadFile (Join-Path $project 'vendor/JUCE/LICENSE.md') 'app/Licenses/JUCE.md'
    Add-PayloadFile (Join-Path $project 'vendor/linear/LICENSE.txt') 'app/Licenses/Signalsmith Linear.txt'
    Add-PayloadFile (Join-Path $project 'vendor/stretch/LICENSE.txt') 'app/Licenses/Signalsmith Stretch.txt'
    Add-DrumMidiBank $DrumMidiArchive
    $manifestPath = Join-Path $bank 'manifest.json'
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if ($manifest.samples.Count -eq 0) { throw 'The starter bank manifest has no sounds.' }
    Add-PayloadFile $manifestPath 'app/Bank/manifest.json'
    $features = Join-Path $bank 'features.json'
    if (Test-Path -LiteralPath $features -PathType Leaf) { Add-PayloadFile $features 'app/Bank/features.json' }
    foreach ($sample in $manifest.samples) {
        $relative = $sample.file.Replace('\','/')
        if ($sample.license -ne 'CC0-1.0' -or $relative.StartsWith('/') -or ($relative.Split('/') -contains '..')) {
            throw ("Invalid starter bank entry: " + $relative)
        }
        $source = Join-Path $bank $relative
        if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $sample.sha256) {
            throw ("Starter sample hash mismatch: " + $relative)
        }
        Add-PayloadFile $source ("app/Bank/" + $relative)
    }
}
finally { $zip.Dispose(); $stream.Dispose() }

$builtSetup = Join-Path $scratch 'Loop Meridian Setup.exe'
& $compiler @cscArguments "/resource:$payload,LoopMeridian.Payload" "/out:$builtSetup" @sources
if ($LASTEXITCODE) { throw 'Setup executable compilation failed.' }
Copy-Item -LiteralPath $builtSetup -Destination $destinationPath -Force
Get-Item -LiteralPath $destinationPath | Select-Object Name,Length,@{Name='Version';Expression={$_.VersionInfo.ProductVersion}}
