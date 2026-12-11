$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$vendor = Join-Path $root 'vendor'
New-Item -ItemType Directory -Force $vendor | Out-Null

$repos = @(
    @{ Folder='JUCE'; Url='https://github.com/juce-framework/JUCE.git'; Tag='8.0.12'; Commit='29396c22c93392d6738e021b83196283d6e4d850' },
    @{ Folder='linear'; Url='https://github.com/Signalsmith-Audio/linear.git'; Tag='0.6.4'; Commit='de55e6a50ffcf6f8f43f649692d94691c7025151' },
    @{ Folder='stretch'; Url='https://github.com/Signalsmith-Audio/signalsmith-stretch.git'; Tag='1.4.0'; Commit='a670068d9aeb64913331d5cc29337b19a457a7df' }
)
foreach ($repo in $repos) {
    $target = Join-Path $vendor $repo.Folder
    if (-not (Test-Path -LiteralPath (Join-Path $target 'CMakeLists.txt'))) {
        git -c advice.detachedHead=false clone --depth 1 --branch $repo.Tag $repo.Url $target
        if ($LASTEXITCODE -ne 0) { throw ('Clone failed: ' + $repo.Folder) }
    }
    if (Test-Path -LiteralPath (Join-Path $target '.git')) {
        $head = git -C $target rev-parse HEAD
        if ($LASTEXITCODE -ne 0 -or $head -ne $repo.Commit) { throw ('Dependency revision mismatch: ' + $repo.Folder) }
    }
}

$sqliteDir = Join-Path $vendor 'sqlite-amalgamation-3510200'
if (-not (Test-Path -LiteralPath (Join-Path $sqliteDir 'sqlite3.c'))) {
    $zip = Join-Path $vendor 'sqlite-amalgamation-3510200.zip'
    Invoke-WebRequest -UseBasicParsing -Uri 'https://sqlite.org/2026/sqlite-amalgamation-3510200.zip' -OutFile $zip
    if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne '6E2A845A493026BDBAD0618B2B5A0CF48584FAAB47384480ED9F592D912F23EC') {
        throw 'SQLite archive checksum mismatch'
    }
    Expand-Archive -LiteralPath $zip -DestinationPath $vendor -Force
    Remove-Item -LiteralPath $zip
}
