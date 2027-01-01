param(
    [Parameter(Mandatory)][string]$ArtifactDirectory,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [switch]$PackageOnly
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
$releaseFiles = @()
$version = $null
foreach ($architecture in @('x86','x64')) {
    $bundle = Join-Path $ArtifactDirectory "TrayIndicator-$architecture"
    $executable = Join-Path $bundle "bin/$architecture/TrayIndicator.exe"
    $binaryVersion = (Get-Item -LiteralPath $executable).VersionInfo.FileVersion.Trim()
    if ($binaryVersion -notmatch '^\d+\.\d+\.\d+\.\d+$') { throw "Invalid program version: $binaryVersion" }
    if ($version -and $version -ne $binaryVersion) { throw 'Architecture versions do not match' }
    $version = $binaryVersion
    $name = "TrayIndicator-$version-$architecture"
    $standalone = Join-Path $OutputDirectory "$name.exe"
    Copy-Item -LiteralPath $executable -Destination $standalone -Force
    $releaseFiles += $standalone

    $package = Join-Path $OutputDirectory "packages/$architecture"
    New-Item -ItemType Directory -Force -Path $package | Out-Null
    Copy-Item -LiteralPath $executable -Destination (Join-Path $package 'TrayIndicator.exe') -Force
    foreach ($file in @('README.md','THIRD_PARTY_NOTICES.md')) {
        Copy-Item -LiteralPath (Join-Path $bundle $file) -Destination $package -Force
    }
    foreach ($directory in @('assets','licenses')) {
        Copy-Item -LiteralPath (Join-Path $bundle $directory) -Destination $package -Recurse -Force
    }
    $archive = Join-Path $OutputDirectory "$name.zip"
    Compress-Archive -Path (Join-Path $package '*') -DestinationPath $archive -Force
    $releaseFiles += $archive
}
$checksums = Join-Path $OutputDirectory 'SHA256SUMS.txt'
$checksumLines = foreach ($file in $releaseFiles) {
    '{0}  {1}' -f (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant(),(Split-Path -Leaf $file)
}
$checksumLines | Set-Content -LiteralPath $checksums -Encoding utf8NoBOM
$releaseFiles += $checksums
if ($PackageOnly) {
    Get-Item -LiteralPath $releaseFiles | Select-Object Name,Length
    return
}

$repository = $env:GITHUB_REPOSITORY
$sourceCommit = $env:GITHUB_SHA
$buildNumber = $env:GITHUB_RUN_NUMBER
if (!$repository -or !$sourceCommit -or !$buildNumber) { throw 'GitHub Actions release identity is missing' }
$branchTip = & gh api "repos/$repository/git/ref/heads/main" --jq .object.sha
if ($LASTEXITCODE -ne 0) { throw 'Failed to read main branch' }
if ($branchTip -ne $sourceCommit) {
    Write-Output 'A newer main commit exists; skip publishing this older build.'
    return
}
function Read-Release([string]$Tag) {
    $response = & gh release view $Tag --repo $repository --json tagName,targetCommitish,assets,isDraft,isImmutable,url 2>$null
    if ($LASTEXITCODE -eq 0) { return ($response | ConvertFrom-Json) }
    return $null
}
$tag = "v$version"
$existing = Read-Release $tag
$tagSha = & gh api "repos/$repository/git/ref/tags/$tag" --jq .object.sha 2>$null
if ($LASTEXITCODE -ne 0) { $tagSha = $null }
$changelogSection = ''
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$changelogPath = Join-Path $repoRoot 'CHANGELOG.md'
if (Test-Path -LiteralPath $changelogPath) {
    $lines = Get-Content -LiteralPath $changelogPath -Encoding utf8
    $headerPattern = '^##\s+v?' + [regex]::Escape($version) + '\b'
    $collecting = $false
    $captured = New-Object System.Collections.Generic.List[string]
    foreach ($line in $lines) {
        if ($line -match '^##\s+') {
            if ($collecting) { break }
            if ($line -match $headerPattern) { $collecting = $true; continue }
        } elseif ($collecting) {
            $captured.Add($line)
        }
    }
    $body = ($captured -join "`n").Trim()
    if ($body) {
        $changelogSection = "`n`n## 更新记录`n`n$body"
    }
}
$notes = @"
## 下载

- 64 位 Windows：下载 TrayIndicator-$version-x64.exe，或包含 README 与许可证的 x64 ZIP 完整包。
- 32 位 Windows：下载 TrayIndicator-$version-x86.exe，或对应的 x86 ZIP 完整包。
- SHA256SUMS.txt 提供下载文件的 SHA-256 校验值。$changelogSection

## 功能

锁定键提示、设备电量、音量与物理静音状态、按键禁用、自定义捕获和老板键；内置简体中文与 English。功能说明、兼容边界和参考项目许可见 ZIP 内 README.md 与 THIRD_PARTY_NOTICES.md。

## 本次构建

程序版本：$version
源码提交：$sourceCommit
构建记录：$env:GITHUB_SERVER_URL/$repository/actions/runs/$env:GITHUB_RUN_ID
"@
$notesFile = Join-Path $OutputDirectory 'release-notes.md'
$notes | Set-Content -LiteralPath $notesFile -Encoding utf8NoBOM
$expectedNames = @($releaseFiles | ForEach-Object { Split-Path -Leaf $_ })
if ($existing) {
    $missing = @($expectedNames | Where-Object { $_ -notin @($existing.assets.name) })
    if (!$existing.isDraft -and $existing.targetCommitish -eq $sourceCommit -and $tagSha -eq $sourceCommit -and $missing.Count -eq 0) {
        Write-Output "Release already up to date: $($existing.url)"
        return
    }
    if ($existing.isImmutable) { throw 'Existing immutable release cannot be updated' }
    if ($tagSha -and $tagSha -ne $sourceCommit) {
        & gh api -X PATCH "repos/$repository/git/refs/tags/$tag" -f "sha=$sourceCommit" -F force=true | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "Failed to update tag $tag" }
    }
    foreach ($asset in @($existing.assets)) {
        if ($asset.name -notin $expectedNames) {
            & gh release delete-asset $tag $asset.name --repo $repository --yes
            if ($LASTEXITCODE -ne 0) { throw "Failed to delete stale asset $($asset.name)" }
        }
    }
    & gh release upload $tag @releaseFiles --repo $repository --clobber
    if ($LASTEXITCODE -ne 0) { throw 'Release upload failed' }
    & gh release edit $tag --repo $repository --target $sourceCommit --title "TrayIndicator $version" --draft=false --latest --notes-file $notesFile
    if ($LASTEXITCODE -ne 0) { throw 'Release publication failed' }
} else {
    if ($tagSha -and $tagSha -ne $sourceCommit) {
        & gh api -X PATCH "repos/$repository/git/refs/tags/$tag" -f "sha=$sourceCommit" -F force=true | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "Failed to update tag $tag" }
    }
    & gh release create $tag @releaseFiles --repo $repository --target $sourceCommit --title "TrayIndicator $version" --notes-file $notesFile --latest
    if ($LASTEXITCODE -ne 0) { throw 'Release creation failed' }
}
Write-Output "Published release: $env:GITHUB_SERVER_URL/$repository/releases/tag/$tag"
