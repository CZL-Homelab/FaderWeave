# SPDX-License-Identifier: AGPL-3.0-only
#Requires -Version 7.0
# Creates a private, unsigned Windows build from one reviewed commit.
[CmdletBinding()]
param([ValidateSet('development', 'preview')][string]$Channel = 'development')
$Channel = $Channel.ToLowerInvariant()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
function Invoke-CheckoutGit {
    & git -c core.fsmonitor=false @args
    if ($LASTEXITCODE) { throw 'Git command failed' }
}
function Get-CleanRevision {
    if (Invoke-CheckoutGit status --porcelain --untracked-files=normal) {
        throw 'Commit the reviewed files first. The desktop package includes source from HEAD.'
    }
    $sha = Invoke-CheckoutGit rev-parse --verify HEAD
    if ($sha -notmatch '^[a-f0-9]{40}$') { throw 'Unexpected revision' }
    return $sha
}
function Get-ArchiveFiles([string]$File) {
    $archive = [IO.Compression.ZipFile]::OpenRead($File)
    try {
        foreach ($entry in $archive.Entries) {
            if ($entry.Name) { $entry.FullName.Replace('\','/') }
        }
    } finally { $archive.Dispose() }
}
function Get-Sum([string]$File) {
    return (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant()
}

Push-Location -LiteralPath $root
try {
    $revision = Get-CleanRevision
    $version = (Get-Content -LiteralPath package.json -Raw | ConvertFrom-Json).version
    if ($version -notmatch '^\d+\.\d+\.\d+(?:-[a-z0-9.-]+)?$') { throw 'Unexpected version' }
    $suffix = if ($Channel -eq 'preview') { '-preview' } else { '' }
    $name = "FaderWeave-$version$suffix-x64-$($revision.Substring(0,8))"
    $base = Join-Path $root 'dist\desktop'
    $dir = Join-Path $base $name
    $zip = "$dir.zip"
    if ((Test-Path -LiteralPath $dir) -or (Test-Path -LiteralPath $zip) -or (Test-Path -LiteralPath "$zip.sha256")) {
        throw "This build already exists in $base. Keep it or move it before rebuilding."
    }

    & node scripts/check.mjs --staged
    if ($LASTEXITCODE) { throw 'Source review failed' }
    $tree = Invoke-CheckoutGit ls-tree -r $revision
    if ($tree -match '^(?!100(644|755) blob )') { throw 'Review symlinks and submodules first' }
    & "$PSScriptRoot\build-desktop.ps1" -Channel $Channel -SelfTest
    if ((Get-CleanRevision) -ne $revision) { throw 'Checkout changed during build' }

    $app = Join-Path $root ".private\windows-x64$suffix\Release\FaderWeave.exe"
    $identity = (Get-Item -LiteralPath $app).VersionInfo
    if ($identity.ProductVersion -cne $version -or $identity.FileVersion -cne $version -or
        $identity.Comments -cne "$Channel git $revision") {
        throw 'Desktop version, channel or source differs from the reviewed commit'
    }
    $notices = @('LICENSE','LICENSES/GPL-3.0-only.txt','LICENSES/WebView2.txt','THIRD_PARTY_NOTICES.md')
    $companion = @('Start-Remote.cmd','services/remote.mjs','services/remote-launcher.mjs','services/start-remote.mjs',
        'apps/remote/index.html','apps/remote/phone.css','apps/remote/phone.mjs','apps/console/mark.svg',
        'apps/console/theme.js','apps/console/themes.css',
        'docs/remote.md','docs/remote.zh-CN.md','docs/control-api.md','docs/control-api.openapi.json')
    $files = @('FaderWeave.exe','START-HERE.txt','Source.zip','BUILD.txt') + $notices + $companion
    New-Item -ItemType Directory -Path (Join-Path $dir 'LICENSES') | Out-Null
    Copy-Item -LiteralPath $app -Destination $dir
    $quick = Get-Content -LiteralPath 'docs\desktop-quickstart.txt' -Raw -Encoding utf8
    "FaderWeave $version · $Channel · $revision`n`n$quick" |
        Set-Content -LiteralPath (Join-Path $dir 'START-HERE.txt') -Encoding utf8NoBOM -NoNewline
    foreach ($file in ($notices + $companion)) {
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent (Join-Path $dir $file)))
        Copy-Item -LiteralPath $file -Destination (Join-Path $dir $file)
    }
    # The remote source offer follows this package even after main advances.
    $phone = Join-Path $dir 'apps/remote/index.html'
    $repo = 'https://github.com/CZL-Homelab/FaderWeave'
    $html = [IO.File]::ReadAllText($phone)
    if (!$html.Contains('href="' + $repo + '"')) { throw 'Remote source link missing' }
    [IO.File]::WriteAllText($phone, $html.Replace('href="' + $repo + '"', 'href="' + $repo + '/tree/' + $revision + '"'))
    $source = Join-Path $dir 'Source.zip'
    Invoke-CheckoutGit archive --format=zip --prefix=FaderWeave/ "--output=$source" $revision
    $expected = Invoke-CheckoutGit ls-tree -r --name-only $revision | ForEach-Object { "FaderWeave/$_" }
    if (Compare-Object $expected (Get-ArchiveFiles $source) -CaseSensitive) { throw 'Source archive mismatch' }

    @("FaderWeave $version | Windows x64 | $Channel | unsigned build",
      "https://github.com/CZL-Homelab/FaderWeave/tree/$revision",
      'Source.zip contains the corresponding source, licenses and build scripts.',
      'See FaderWeave/docs/desktop.md in Source.zip for build instructions.') |
        Set-Content -LiteralPath (Join-Path $dir 'BUILD.txt') -Encoding utf8NoBOM
    $files | ForEach-Object { "$(Get-Sum (Join-Path $dir $_))  $_" } |
        Set-Content -LiteralPath (Join-Path $dir 'SHA256SUMS.txt') -Encoding utf8NoBOM
    [IO.Compression.ZipFile]::CreateFromDirectory($dir,$zip,[IO.Compression.CompressionLevel]::Optimal,$true)
    $expected = ($files + 'SHA256SUMS.txt') | ForEach-Object { "$name/$_" }
    if (Compare-Object $expected (Get-ArchiveFiles $zip) -CaseSensitive) { throw 'Desktop archive mismatch' }
    $hash = "$(Get-Sum $zip)  $name.zip"
    Set-Content -LiteralPath "$zip.sha256" -Value $hash -Encoding utf8NoBOM
    Write-Output $zip
    Write-Output $hash
} finally { Pop-Location }
