param(
    [Parameter(Mandatory)][string]$ArchiveDirectory,
    [Parameter(Mandatory)][string]$BaseBank,
    [Parameter(Mandatory)][string]$Destination
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$destinationPath = [System.IO.Path]::GetFullPath($Destination)
New-Item -ItemType Directory -Force -Path $destinationPath | Out-Null
$entries = [System.Collections.Generic.List[object]]::new()
$hashes = [System.Collections.Generic.HashSet[string]]::new()
$cc0 = 'https://creativecommons.org/publicdomain/zero/1.0/'
$stargateRevision = 'dbfd6ec52d4ed53b60bdbea5fc6adf295127c027'
$phaziteRevision = 'bd71faf5035e8aa278ebfe3f4dc68804ae7bc5ca'
$pitchClasses = @{ C=0; 'C#'=1; DB=1; D=2; 'D#'=3; EB=3; E=4; F=5; 'F#'=6; GB=6; G=7; 'G#'=8; AB=8; A=9; 'A#'=10; BB=10; B=11 }

function Archive([string]$Name) {
    [System.IO.Compression.ZipFile]::OpenRead((Join-Path $ArchiveDirectory $Name))
}
function ReadJson($Entry) {
    $stream = [System.IO.StreamReader]::new($Entry.Open())
    try { $stream.ReadToEnd() | ConvertFrom-Json } finally { $stream.Dispose() }
}
function SourceLink([string]$Url, [string]$Path) {
    $Url + '/' + (($Path.Split('/') | ForEach-Object { [Uri]::EscapeDataString($_) }) -join '/')
}
function DisplayName([string]$Name) {
    (($Name -creplace '([a-z])([A-Z])', '$1 $2') -replace '[_-]+', ' ').Trim()
}
function Metadata([string]$File, [string]$Name, [string]$Source, [string]$Author,
    [string]$Category, [string]$Kind, [string]$Tags, [string]$Url, [string]$Evidence, [string]$Group) {
    [ordered]@{
        file=$File; name=$Name; source=$Source; author=$Author; category=$Category; kind=$Kind
        tags=$Tags; group=$Group; sourceUrl=$Url; license='CC0-1.0'; licenseUrl=$cc0; licenseEvidence=$Evidence
    }
}
function AddZipAudio($Entry, $Meta) {
    if (!$Entry -or $Entry.Length -eq 0) { throw ('Missing archive entry: ' + $Meta.name) }
    $target = Join-Path $destinationPath $Meta.file
    [System.IO.Compression.ZipFileExtensions]::ExtractToFile($Entry, $target, $true)
    $Meta.sha256 = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($hashes.Add($Meta.sha256)) { $entries.Add($Meta) }
}
function MusicalMetadata($Meta, [string]$Stem) {
    if ($Meta.kind -eq 'loop') {
        if ($Stem -match '(?:^|[_ -])(\d{2,3})\s*bpm(?:$|[_ -])') { $Meta.bpm = [int]$Matches[1] }
        elseif ($Stem -match '^(\d{2,3})[_ -]') { $Meta.bpm = [int]$Matches[1] }
        if ($Meta.category -notin @('drums','fx')) {
            $pitch = $null
            $minor = $false
            if ($Stem -match '\d{2,3}bpm[_ -]([A-G][#b]?)(m?)(?:$|[_ -])') {
                $pitch = $Matches[1]
                $minor = $Matches[2] -eq 'm'
            } elseif ($Stem -match '[_ -]([A-G][#b]?)[_ -](?:(?:Natural|Harmonic)[_ -])?(Major|Minor)(?:$|[_ -])') {
                $pitch = $Matches[1]
                $minor = $Matches[2] -eq 'Minor'
            }
            if ($pitch -and $pitchClasses.ContainsKey($pitch)) {
                $Meta.key = $pitchClasses[$pitch]
                $Meta.mode = if ($minor) { 'minor' } else { 'major' }
            }
        }
    }
    if ($Meta.kind -eq 'shot' -and $Meta.category -in @('bass','melody')) {
        if ($Stem -match '(?:^|[_ -])([A-G][#b]?)([0-8])(?:$|[_ -])') {
            $Meta.rootMidi = ([int]$Matches[2] + 1) * 12 + $pitchClasses[$Matches[1]]
        } elseif ($Meta.category -eq 'bass' -and $Stem -match ' ([A-G][#b]?)$') {
            $Meta.rootMidi = 36 + $pitchClasses[$Matches[1]]
        }
    }
}

$base = Get-Content -LiteralPath (Join-Path $BaseBank 'manifest.json') -Raw | ConvertFrom-Json
foreach ($sound in $base.samples) {
    if ($sound.source -notin @('VCSL','Virtuosity Drums')) { continue }
    if ([System.IO.Path]::GetFullPath($BaseBank) -ne $destinationPath)
        { Copy-Item -LiteralPath (Join-Path $BaseBank $sound.file) -Destination (Join-Path $destinationPath $sound.file) -Force }
    if ($hashes.Add($sound.sha256)) { $entries.Add($sound) }
}

$stargate = Archive 'Stargate.zip'
try {
    $prefix = "stargate-sample-pack-$stargateRevision/stargate-sample-pack/"
    $baseUrl = "https://github.com/stargatedaw/stargate-sample-pack/blob/$stargateRevision/stargate-sample-pack"
    $evidence = "https://github.com/stargatedaw/stargate-sample-pack/blob/$stargateRevision/LICENSE"
    $seenGroups = @{}
    foreach ($entry in $stargate.Entries) {
        if (!$entry.FullName.StartsWith($prefix) -or $entry.Name -notmatch '\.(wav|aiff|flac)$') { continue }
        $relative = $entry.FullName.Substring($prefix.Length)
        $stem = [IO.Path]::GetFileNameWithoutExtension($entry.Name)
        $name = DisplayName $stem
        $kind = 'shot'; $category = 'drums'; $tags = 'drums'; $author = 'Fugue State Audio'; $sourceUrl = SourceLink $baseUrl $relative
        $group = ($relative.Split('/') | Select-Object -SkipLast 1) -join '/'
        if ($relative -match '^freesound/drums/(bongo|clap|cymbal/(?:closed|crash|open)|kick|snare)/' -and
            $stem -notmatch 'knife-party|ai-snare|tapesnare-(?:18|21)$' -and $stem -match '^(\d+)__(.*?)__(.*)$') {
            $author = $Matches[2]
            $sourceUrl = "https://freesound.org/s/$($Matches[1])/"
            $name = DisplayName $Matches[3]
            $tags = 'drums ' + (DisplayName ($relative.Split('/')[-2]))
            if ($relative -match 'cymbal/(open|closed)/') { $tags += ' hat' }
        } elseif ($relative -match '^fugue-state-audio/loops/') {
            $kind = 'loop'; $tags = 'electronic drum groove'
        } elseif ($relative -match '^fugue-state-audio/(synth-fx|guitar-fx)/') {
            $category = 'fx'; $tags = 'effects transition guitar'
            if ($stem -eq 'spookscape') { $category = 'texture'; $kind = 'texture'; $tags = 'ambient texture dark' }
        } elseif ($relative -match '^microlag/Loops/' -and $stem -notmatch '_\d{1,2}-\d{1,2}_') {
            $kind = 'loop'; $author = 'Microlag'
            if ($stem -match '^Bass') { $category = 'bass'; $tags = 'bass musical progression' }
            elseif ($stem -match '^Drums') { $tags = 'drums acoustic groove' }
            elseif ($stem -match '^Ambience') { $category = 'texture'; $kind = 'texture'; $tags = 'ambience texture' }
            elseif ($stem -match '^FX') { $category = 'fx'; $tags = 'effects transition' }
            elseif ($stem -match '^Guitar') { $category = 'melody'; $tags = 'melodic guitar acoustic' }
            else { $category = 'melody'; $tags = 'melodic instrument chords' }
        } else { continue }
        if ($kind -eq 'loop') { $group += '/' + $stem }
        if (!$seenGroups.ContainsKey($group)) { $seenGroups[$group] = 0 }
        if ($seenGroups[$group] -ge 5) { continue }
        $seenGroups[$group]++
        $slug = ($stem -replace '[^a-zA-Z0-9#.-]+','-').ToLowerInvariant().Replace('#','s')
        $meta = Metadata ('sg-' + $slug + [IO.Path]::GetExtension($entry.Name)) $name 'Stargate' $author $category $kind $tags $sourceUrl $evidence $group
        MusicalMetadata $meta $stem
        AddZipAudio $entry $meta
    }
} finally { $stargate.Dispose() }

$phazite = Archive 'Phazite.zip'
try {
    $prefix = "phazite-sounds-$phaziteRevision/pack/"
    $sourceUrl = "https://github.com/august-byrne/phazite-sounds/blob/$phaziteRevision/pack"
    $evidence = "$sourceUrl/sources.json"
    $pack = ReadJson ($phazite.GetEntry($prefix + 'sources.json'))
    foreach ($sound in $pack.sounds) {
        $relative = $sound.file
        if ($sound.licence -ne 'CC0-1.0' -or
            $relative -notmatch '^(808s|Loops|FX|Drums/(Claps|Hats|Kicks|Snares))/' -or
            $relative -match '(Hat (Closed Tight|Pedal)|Kick Acoustic\.flac|Snare (Brush|Acoustic)\.flac|Snare Rim|\bALT\b)') { continue }
        $name = [IO.Path]::GetFileNameWithoutExtension($relative)
        $kind = 'shot'; $category = 'drums'; $tags = $relative.Split('/')[-2] + ' ' + $name.ToLowerInvariant()
        if ($relative.StartsWith('808s/')) { $category = 'bass'; $tags += ' bass electronic' }
        if ($relative.StartsWith('Loops/')) { $kind = 'loop'; $tags += ' drum groove' }
        if ($relative.StartsWith('FX/')) { $category = 'fx'; $tags += ' effects transition' }
        $author = ($sound.sources | ForEach-Object { $_.author } | Where-Object { $_ } | Select-Object -Unique) -join ', '
        if (!$author) { $author = 'Phazite Sounds contributors' }
        $slug = ($name -replace '[^a-zA-Z0-9.-]+','-').ToLowerInvariant()
        $meta = Metadata ('pz-' + $slug + '.flac') $name 'Phazite Sounds' $author $category $kind $tags (SourceLink $sourceUrl $relative) $evidence $name
        $meta.originalSources = @($sound.sources)
        $meta.processing = $sound.made
        MusicalMetadata $meta $name
        if ($kind -eq 'loop' -and $sound.beats) { $meta.beats = $sound.beats }
        AddZipAudio ($phazite.GetEntry($prefix + $relative)) $meta
    }
} finally { $phazite.Dispose() }

foreach ($product in @('ATMD','AT101V')) {
    $pack = Archive "AudioTools-$product.zip"
    try {
        $site = 'https://audiotools.com.ar/samplepack/'
        $instruments = @{}
        $loopNames = @{
            epchords='Electric Piano Chords'; funkbass='Funk Bass'; harpsiarp='Harpsichord Arp'
            lucky='Singing Lead'; squelch='Squelch Bass'; strings='Slow Strings'; drums='Drum Machine Groove'
            acidline='Acid Line'; darkdrone='Dark Drone'; glassarp='Glass Arp'; housebass='Offbeat House Bass'
            italooctaves='Italo Octaves'; minimalpulse='Minimal Pulse'; technostab='Techno Stabs'
        }
        foreach ($entry in $pack.Entries) {
            if ($entry.Name -notmatch '\.wav$') { continue }
            $stem = [IO.Path]::GetFileNameWithoutExtension($entry.Name)
            $name = $stem.Substring($product.Length + 1)
            $kind = 'shot'; $category = 'melody'
            if ($entry.FullName -match '/Loops/') { $kind = 'loop' }
            elseif ($name -match 'Texture$') { $kind = 'texture'; $category = 'texture' }
            elseif ($entry.FullName -notmatch '/OneShots/' -or $name -match '_v70$') { continue }
            if ($name -match 'bass|acid|squelch|rumble|pulse|italo') { $category = 'bass' }
            elseif ($name -match 'laser') { $category = 'fx' }
            elseif ($name -match 'kick|hihat|snare|zaptom|^drums') { $category = 'drums' }
            elseif ($name -match 'darkdrone') { $category = 'texture' }
            if ($kind -eq 'texture') { $category = 'texture' }
            $instrument = $name.Split('_')[0]
            if ($kind -eq 'shot') {
                if (!$instruments.ContainsKey($instrument)) { $instruments[$instrument] = 0 }
                if ($instruments[$instrument] -ge 2) { continue }
                $instruments[$instrument]++
            }
            $display = if ($kind -eq 'loop' -and $loopNames.ContainsKey($instrument)) { $loopNames[$instrument] }
                else { DisplayName ($name -replace '_v\d+$' -replace '_(0[1-9])$') }
            $tags = 'synth electronic ' + $display.ToLowerInvariant()
            $meta = Metadata ('at-' + ($stem.ToLowerInvariant() -replace '_','-') + '.wav') $display 'Audio Tools' 'Audio Tools / Digital Hub' $category $kind $tags $site $site ($product + ' ' + $name.Split('_')[0])
            $meta.pack = $product
            MusicalMetadata $meta $stem
            AddZipAudio $entry $meta
        }
    } finally { $pack.Dispose() }
}

$manifest = [ordered]@{ schema=1; samples=@($entries) }
$manifest | ConvertTo-Json -Depth 9 | Set-Content -LiteralPath (Join-Path $destinationPath 'manifest.json') -Encoding utf8
$entries | Group-Object { $_.source } | Sort-Object Name | ForEach-Object { '{0}: {1}' -f $_.Name,$_.Count }
'Total: ' + $entries.Count
