[CmdletBinding(DefaultParameterSetName = 'List')]
param(
    [Parameter(ParameterSetName = 'List')]
    [switch] $List,

    [Parameter(Mandatory = $true, ParameterSetName = 'Download')]
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9._-]*\.(exe|zip)$')]
    [string] $AssetName,

    [Parameter(Mandatory = $true, ParameterSetName = 'Download')]
    [string] $Destination
)

# Only queries the official public repository and downloads verified files.
# It does not launch any downloaded file or install software.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = 'Project-fuxi/LexKey'
$api = "https://api.github.com/repos/$repo/releases/latest"
$headers = @{
    'Accept' = 'application/vnd.github+json'
    'User-Agent' = 'LexKey-release-client'
    'X-GitHub-Api-Version' = '2022-11-28'
}
try {
    $release = Invoke-RestMethod -Uri $api -Headers $headers -Method Get
}
catch {
    $property = $_.Exception.PSObject.Properties['Response']
    $response = if ($null -ne $property) { $property.Value } else { $null }
    if ($null -ne $response -and [int]$response.StatusCode -eq 404) {
        throw 'No published stable LexKey release was found. Do not substitute a source archive or draft build.'
    }
    throw
}
if ($null -eq $release -or $release.draft -or $release.prerelease -or -not $release.published_at) {
    throw 'No published stable LexKey release was found.'
}
$tag = [string] $release.tag_name
if ($tag -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*$') {
    throw 'Unexpected release tag; use the official release page to review it.'
}

if ($PSCmdlet.ParameterSetName -eq 'List') {
    Write-Output "Stable release: $tag"
    $release.assets | Select-Object name, size, browser_download_url
    return
}

function Get-OfficialAsset {
    param([string] $Name)
    $matches = @($release.assets | Where-Object { $_.name -ceq $Name -and $_.state -eq 'uploaded' })
    if ($matches.Count -ne 1) {
        throw "Exactly one uploaded asset named '$Name' is required."
    }
    $asset = $matches[0]
    $expected = "https://github.com/$repo/releases/download/$tag/$Name"
    if ([string]$asset.browser_download_url -cne $expected) {
        throw "Unexpected asset URL for '$Name'."
    }
    if ([long]$asset.size -le 0) {
        throw "Unexpected asset size for '$Name'."
    }
    return $asset
}

function Assert-Asset {
    param($Asset, [string]$Path)
    if ((Get-Item -LiteralPath $Path).Length -ne [long]$Asset.size) {
        throw "Downloaded size mismatch for $($Asset.name)."
    }
    $digestProperty = $Asset.PSObject.Properties['digest']
    if ($null -ne $digestProperty -and $digestProperty.Value) {
        $digest = [string]$digestProperty.Value
        if ($digest -notmatch '^sha256:([a-fA-F0-9]{64})$') {
            throw 'Unexpected release digest algorithm or syntax.'
        }
        $expected = $Matches[1]
        if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $expected) {
            throw "GitHub asset digest mismatch for $($Asset.name)."
        }
    }
}

if ($AssetName -match '(?i)(source|debug|unsigned|candidate|preview|test|rollback)') {
    throw 'This script does not download source, debug, unsigned or internal build assets.'
}
$binary = Get-OfficialAsset -Name $AssetName
$manifest = Get-OfficialAsset -Name 'SHA256SUMS.txt'
$destinationPath = [IO.Path]::GetFullPath($Destination)
if (-not (Test-Path -LiteralPath $destinationPath)) {
    New-Item -ItemType Directory -Path $destinationPath | Out-Null
}
if (-not (Test-Path -LiteralPath $destinationPath -PathType Container)) {
    throw 'Destination must be a directory.'
}
$target = Join-Path $destinationPath $AssetName
if (Test-Path -LiteralPath $target) {
    throw "Destination file already exists; it will not be overwritten: $target"
}

$id = [Guid]::NewGuid().ToString('N')
$tempManifest = Join-Path $destinationPath ".$id.sha256.partial"
$tempBinary = Join-Path $destinationPath ".$id.$AssetName.partial"
try {
    Invoke-WebRequest -Uri $manifest.browser_download_url -UseBasicParsing -OutFile $tempManifest
    Assert-Asset -Asset $manifest -Path $tempManifest
    $declaredHashes = @()
    foreach ($line in Get-Content -LiteralPath $tempManifest -Encoding UTF8) {
        if ($line -match '^([a-fA-F0-9]{64})\s+\*?(.+)$') {
            $hash = $Matches[1]
            $name = $Matches[2]
            if ($name -ceq $AssetName) { $declaredHashes += $hash }
        }
    }
    if ($declaredHashes.Count -ne 1) {
        throw "The manifest must contain exactly one checksum for '$AssetName'."
    }
    $expectedHash = $declaredHashes[0]
    Invoke-WebRequest -Uri $binary.browser_download_url -UseBasicParsing -OutFile $tempBinary
    Assert-Asset -Asset $binary -Path $tempBinary
    $actualHash = (Get-FileHash -LiteralPath $tempBinary -Algorithm SHA256).Hash
    if ($actualHash -ne $expectedHash) {
        throw "SHA-256 mismatch for '$AssetName'; the file will not be kept."
    }
    if ([IO.Path]::GetExtension($AssetName) -ieq '.exe') {
        # Authenticode uses file type for trust verification; keep temporary EXE
        # extension while checking, never execute the temporary artifact.
        $tempExe = Join-Path $destinationPath ".$id.verify.exe"
        [IO.File]::Move($tempBinary, $tempExe)
        $tempBinary = $tempExe
        $signature = Get-AuthenticodeSignature -LiteralPath $tempBinary
        if ($signature.Status -ne 'Valid' -or $null -eq $signature.SignerCertificate) {
            throw "Windows Authenticode verification failed: $($signature.Status)"
        }
        Write-Output "Signer: $($signature.SignerCertificate.Subject)"
    }
    # Atomic no-replace move on the destination volume.
    [IO.File]::Move($tempBinary, $target)
    Write-Output "Release: $tag"
    Write-Output "File: $target"
    Write-Output "SHA-256: $actualHash"
    Write-Output 'Verified download. Review release instructions before installation.'
}
finally {
    foreach ($partial in @($tempManifest, $tempBinary)) {
        if (Test-Path -LiteralPath $partial -PathType Leaf) {
            Remove-Item -LiteralPath $partial -Force
        }
    }
}
