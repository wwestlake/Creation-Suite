<#
.SYNOPSIS
  Sets the shared build secrets (AWS credentials for the creation-suite-build-cache S3 bucket) on every
  Djehuti / Creation / Frust app repository, so a new app's release workflow works without a manual secret setup.

.DESCRIPTION
  GitHub has no account-level Actions secrets for a personal account (org-level secrets need an organization),
  so each repository holds its own copy. This script is the single, documented way to keep them identical.
  Values are read from the master credentials file, held in memory, sent to GitHub over stdin, and never printed,
  logged or written anywhere.

  Repositories: every non-fork, non-archived repo owned by -Owner whose name matches -Pattern, minus -Exclude.
  Default pattern: Creation*, Djehuti*, Frust*, djehuti-research. Default exclusion: djehuti (the website repo,
  which has its own deploy secrets).

.PARAMETER WhatIf   List what would be set without changing anything.
.PARAMETER Repo     Set on only these repos (e.g. when adding one new app): -Repo DjehutiCAD

.EXAMPLE
  .\Sync-GitHubSecrets.ps1 -WhatIf
  .\Sync-GitHubSecrets.ps1
  .\Sync-GitHubSecrets.ps1 -Repo DjehutiCAD

.NOTES
  Needs: gh authenticated as the repo owner with permission to write Actions secrets.
  Credentials file: D:\CreationSuite-Workspaces\CREDENTIALS-MASTER.txt (section "AWS S3 ACCESS").
  See docs\GITHUB_SECRETS.md.
#>
[CmdletBinding(SupportsShouldProcess)]
param(
    [string]$Owner = 'wwestlake',
    [string[]]$Pattern = @('^Creation', '^Djehuti', '^Frust', '^djehuti-research$'),
    [string[]]$Exclude = @('djehuti'),
    [string[]]$Repo,
    [string]$CredentialsFile = 'D:\CreationSuite-Workspaces\CREDENTIALS-MASTER.txt'
)
$ErrorActionPreference = 'Stop'

# Secret name -> label in the credentials file's AWS section.
$map = [ordered]@{ AWS_ACCESS_KEY_ID = 'Access Key ID'; AWS_SECRET_ACCESS_KEY = 'Secret Access Key' }

# --- read values (memory only) -------------------------------------------------------------
if (-not (Test-Path $CredentialsFile)) { throw "Credentials file not found: $CredentialsFile" }
$lines = Get-Content $CredentialsFile
$start = ($lines | Select-String -Pattern 'AWS S3 ACCESS' | Select-Object -First 1).LineNumber
if (-not $start) { throw "No 'AWS S3 ACCESS' section in the credentials file." }
$section = $lines[$start..([Math]::Min($lines.Count - 1, $start + 25))]
$values = @{}
foreach ($name in $map.Keys) {
    $hit = $section | Where-Object { $_ -match ('^\s*' + [regex]::Escape($map[$name]) + '\s*:\s*(\S+)') } | Select-Object -First 1
    if (-not $hit) { throw "Could not find '$($map[$name])' in the AWS section." }
    $null = $hit -match ('^\s*' + [regex]::Escape($map[$name]) + '\s*:\s*(\S+)')
    $values[$name] = $Matches[1]
}

# --- choose repositories --------------------------------------------------------------------
if ($Repo) { $targets = $Repo }
else {
    $all = gh repo list $Owner --limit 300 --json name,isFork,isArchived | ConvertFrom-Json | Where-Object { -not $_.isFork -and -not $_.isArchived }
    $targets = $all.name | Where-Object { $n = $_; ($Pattern | Where-Object { $n -match $_ }) -and ($Exclude -notcontains $n) } | Sort-Object
}
if (-not $targets) { throw 'No repositories matched.' }

# --- apply ----------------------------------------------------------------------------------
$ok = 0; $failed = @()
foreach ($r in $targets) {
    $full = "$Owner/$r"
    if (-not $PSCmdlet.ShouldProcess($full, ('set ' + ($map.Keys -join ', ')))) { Write-Host "would set on $full"; continue }
    try {
        foreach ($name in $map.Keys) {
            $values[$name] | gh secret set $name --repo $full
            if ($LASTEXITCODE -ne 0) { throw "gh secret set $name failed" }
        }
        Write-Host "set on $full"; $ok++
    } catch { $failed += "$full ($($_.Exception.Message))"; Write-Warning "FAILED $full" }
}
$values.Clear()
Write-Host ("Done: {0} repo(s) updated, {1} failed." -f $ok, $failed.Count)
if ($failed) { $failed | ForEach-Object { Write-Host "  $_" }; exit 1 }
