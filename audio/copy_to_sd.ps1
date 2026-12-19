param(
    [Parameter(Mandatory = $true)]
    [string]$DriveLetter
)

# Normalize drive letter (e.g., "E" or "E:" or "E:\")
$drive = $DriveLetter.TrimEnd('\').TrimEnd(':') + ':\'
$disk = Get-CimInstance Win32_LogicalDisk | Where-Object { $_.DeviceID -eq ($DriveLetter.TrimEnd('\').TrimEnd(':') + ':') }

if (-not $disk) {
    Write-Error "Drive $drive not found. Insert the microSD card and verify its drive letter."
    exit 1
}

if ($disk.FileSystem -ne 'FAT32') {
    Write-Warning "Drive $drive is formatted as '$($disk.FileSystem)'. DFPlayer Mini requires FAT32! No changes were made."
    exit 1
}

if ($disk.DriveType -ne 2) {
    Write-Error "Drive $drive is not a removable disk (DriveType=$($disk.DriveType)). Aborting for safety."
    exit 1
}

$srcDir = Join-Path $PSScriptRoot "MP3"
$dstDir = Join-Path $drive "MP3"

if (-not (Test-Path $srcDir)) {
    Write-Error "Source directory $srcDir does not exist."
    exit 1
}

# Create MP3 directory without erasing any existing unrelated files
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null

# Backup any existing files in /MP3/ that have matching filenames before overwriting
$backupDir = Join-Path $PSScriptRoot ("sd_backup_" + (Get-Date -Format "yyyyMMdd_HHmmss"))
$files = Get-ChildItem -Path $srcDir -Filter "*.mp3" | Sort-Object Name

$copied = 0
$backedUp = 0
foreach ($f in $files) {
    $target = Join-Path $dstDir $f.Name
    if (Test-Path $target) {
        if (-not (Test-Path $backupDir)) { New-Item -ItemType Directory -Force -Path $backupDir | Out-Null }
        Copy-Item -Path $target -Destination (Join-Path $backupDir $f.Name) -Force
        $backedUp++
    }
    Copy-Item -Path $f.FullName -Destination $target -Force
    $copied++
}

# Verify copied byte sizes
$mismatches = 0
foreach ($f in $files) {
    $target = Join-Path $dstDir $f.Name
    if (-not (Test-Path $target) -or (Get-Item $target).Length -ne $f.Length) {
        Write-Warning "Mismatch on $($f.Name)"
        $mismatches++
    }
}

Write-Host "Copied $copied MP3 files to $dstDir (backed up $backedUp existing files; mismatches: $mismatches)."
if ($mismatches -gt 0) { exit 1 }
