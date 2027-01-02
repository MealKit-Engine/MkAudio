# Writes THIRD_PARTY_NOTICES.txt, the licenses of everything this tool links or ships, the way the engine's tools/gen_notices.ps1 does it:
# from third_party/<lib>/mealkit.txt and the library's own license files. The file is never edited by hand. The same script is in every tool.
#   pwsh -NoProfile -File tools/gen_notices.ps1          rewrites THIRD_PARTY_NOTICES.txt
#   pwsh -NoProfile -File tools/gen_notices.ps1 -Check   exit code 1 when a dependency has no license entry or the file is out of date (ctest)
#   -Root <folder>                                       another checkout than the one the script is in
#
# mealkit.txt holds "key value" lines (# comments): name, version, license, source, licenseFile (default LICENSE*), and any number of
#   part <title> | <file>[#comment=<text>|#from=<text>|#protocols]
# for what a library carries inside it: a whole file, the first comment block holding <text>, everything from <text> to the end of the
# file, or the <copyright> elements of the *.xml files of a folder. "licenseFile" takes the same #... endings.
# Our own copied libraries (third_party/mk*, written by their tools/vendor.ps1) need no mealkit.txt: VERSION.txt and LICENSE say it.
param(
    [switch]$Check,
    [string]$Root = ""
)
$ErrorActionPreference = "Stop"
if ($Root -eq "") { $Root = Split-Path -Parent $PSScriptRoot }
$Root = (Resolve-Path $Root).Path.TrimEnd("\", "/")
$utf8 = New-Object System.Text.UTF8Encoding $false
$problems = New-Object System.Collections.Generic.List[string]

# find_package names that are no library to list: the system's own, and Dawn (WebGPU backend, in no release)
$systemPackages = @("Threads", "X11", "Dawn")

function Read-Text([string]$path) { return ([IO.File]::ReadAllText($path, $utf8)).Replace("`r`n", "`n") }

function Read-Meta([string]$dir) {
    $folder = Split-Path -Leaf $dir
    $meta = @{ folder = $folder; dir = $dir; parts = @() }
    $file = Join-Path $dir "mealkit.txt"
    if (Test-Path $file) {
        foreach ($line in ((Read-Text $file) -split "`n")) {
            if ($line -match '^\s*#' -or $line.Trim() -eq "") { continue }
            if ($line -notmatch '^\s*([A-Za-z][A-Za-z0-9]*)\s+(.*?)\s*$') { continue }
            if ($Matches[1] -eq "part") { $meta.parts += $Matches[2] } else { $meta[$Matches[1]] = $Matches[2] }
        }
    } elseif ($folder -like "mk*" -and (Test-Path (Join-Path $dir "VERSION.txt")) -and (Test-Path (Join-Path $dir "LICENSE"))) {
        if ((Read-Text (Join-Path $dir "VERSION.txt")) -notmatch '^(\S+) (\S+ \([0-9a-f]+\))') { $problems.Add("third_party/$folder/VERSION.txt: no version in it"); return $null }
        $meta["name"] = $Matches[1]
        $meta["version"] = $Matches[2]
        if ((Read-Text (Join-Path $dir "LICENSE")) -notmatch '^\s*MIT License') { $problems.Add("third_party/$folder/LICENSE is not the MIT license: add a mealkit.txt"); return $null }
        $meta["license"] = "MIT"
    } else {
        $problems.Add("third_party/$folder has no license entry: add third_party/$folder/mealkit.txt")
        return $null
    }
    foreach ($key in "name", "version", "license") {
        if (-not $meta[$key]) { $problems.Add("third_party/$folder/mealkit.txt has no '$key' line") }
    }
    return $meta
}

# The comment blocks of a source file: /* ... */, or lines starting with // one after another
function Comment-Blocks([string]$text) {
    return [regex]::Matches($text, '(?s)/\*.*?\*/|(?m)(?:^[ \t]*//[^\n]*(?:\n|$))+') | ForEach-Object { $_.Value.TrimEnd() }
}

function License-Text($meta, [string]$spec) {
    $file, $how = $spec -split '#', 2
    $path = Join-Path $meta.dir $file
    $where = "third_party/$($meta.folder)/$file"
    if (-not (Test-Path $path)) { $problems.Add("${where}: license file not found"); return "" }
    $text = ""
    if (-not $how) { $text = Read-Text $path }
    elseif ($how -eq "protocols") {
        $seen = New-Object System.Collections.Generic.List[string]
        $names = [string[]]@(Get-ChildItem $path -File -Filter *.xml | ForEach-Object { $_.Name })
        [Array]::Sort($names, [StringComparer]::Ordinal)
        foreach ($name in $names) {
            foreach ($m in [regex]::Matches((Read-Text (Join-Path $path $name)), '(?s)<copyright>(.*?)</copyright>')) {
                $block = (($m.Groups[1].Value -split "`n" | ForEach-Object { $_.Trim() }) -join "`n").Trim()
                if (-not $seen.Contains($block)) { $seen.Add($block) }
            }
        }
        $text = $seen -join "`n`n----`n`n"
    } elseif ($how -match '^comment=(.+)$') {
        $wanted = $Matches[1]
        $text = [string](Comment-Blocks (Read-Text $path) | Where-Object { $_.Contains($wanted) } | Select-Object -First 1)
    } elseif ($how -match '^from=(.+)$') {
        $all = Read-Text $path
        $at = $all.LastIndexOf($Matches[1], [StringComparison]::Ordinal)
        if ($at -ge 0) { $text = $all.Substring($at) -replace '\s*\*/\s*$', '' }
    } else { $problems.Add("${where}: unknown '#$how'") }
    if (-not $text.Trim()) { $problems.Add("${where}#${how}: no license text there") }
    return $text.TrimEnd()
}

$rule = "=" * 78
function Notice-Block([string]$title, [string]$text) { return "$rule`n$title`n$rule`n$text`n" }

# ---------------------------------------------------------------- The libraries under third_party/
$thirdParty = Join-Path $Root "third_party"
$folders = [string[]]@(Get-ChildItem $thirdParty -Directory | ForEach-Object { $_.Name })
[Array]::Sort($folders, [StringComparer]::OrdinalIgnoreCase)

$name = [regex]::Match((Read-Text (Join-Path $Root "README.md")), '(?m)^# (\S+)').Groups[1].Value
$text = "$name uses the following third-party software. Their licenses require these notices to be distributed with it.`n`n"
$blocks = @(Notice-Block $name (Read-Text (Join-Path $Root "LICENSE")).TrimEnd())
$count = 0
foreach ($folder in $folders) {
    $meta = Read-Meta (Join-Path $thirdParty $folder)
    if ($null -eq $meta) { continue }
    $count++
    $main = $meta["licenseFile"]
    if (-not $main) {
        $main = [string](Get-ChildItem $meta.dir -File | Where-Object { $_.Name -match '^(LICENSE|COPYING)' } | Select-Object -First 1 -ExpandProperty Name)
        if (-not $main) { $problems.Add("third_party/$folder has no license file: name one with 'licenseFile'"); continue }
    }
    $title = "$($meta['name']) $($meta['version'])"
    $blocks += Notice-Block $title (License-Text $meta $main)
    foreach ($part in $meta.parts) {
        $partTitle, $spec = $part -split '\s*\|\s*', 2
        if (-not $spec) { $problems.Add("third_party/$folder/mealkit.txt: 'part $part' has no '| <file>'"); continue }
        $blocks += Notice-Block "${title}: $partTitle" (License-Text $meta $spec)
    }
}
$text += ($blocks -join "`n")

# ---------------------------------------------------------------- Dependencies that don't come from third_party/
$entries = @{} # lower case folder name -> folder
foreach ($folder in $folders) { $entries[$folder.ToLowerInvariant()] = $folder }
$pending = New-Object System.Collections.Generic.Stack[string]
$pending.Push($Root)
while ($pending.Count) {
    $dir = $pending.Pop()
    foreach ($d in (Get-ChildItem -LiteralPath $dir -Directory)) {
        if (@("third_party", "build", "node_modules") -notcontains $d.Name -and -not $d.Name.StartsWith(".") -and
            -not (Test-Path (Join-Path $d.FullName "CMakeCache.txt"))) { $pending.Push($d.FullName) }
    }
    foreach ($f in (Get-ChildItem -LiteralPath $dir -File | Where-Object { $_.Name -eq "CMakeLists.txt" -or $_.Extension -eq ".cmake" })) {
        $cmake = (Read-Text $f.FullName) -replace '(?m)^[ \t]*#.*$', ''
        foreach ($m in [regex]::Matches($cmake, '(?i)\b(FetchContent_Declare|ExternalProject_Add|CPMAddPackage)\s*\(\s*(?:NAME\s+)?([A-Za-z0-9_.-]+)([^)]*)')) {
            $dep = $m.Groups[2].Value
            $folder = $entries[$dep.ToLowerInvariant()]
            if (-not $folder) { $problems.Add("$($f.Name): downloads '$dep', which has no license entry: add third_party/$dep/mealkit.txt and its license"); continue }
            # The entry is for the release that is downloaded
            $url = [regex]::Match($m.Groups[3].Value, '\bURL\s+(\S+)').Groups[1].Value
            $meta = Read-Meta (Join-Path $thirdParty $folder)
            if ($url -and $meta -and -not $url.Contains([string]$meta["version"])) { $problems.Add("third_party/$folder/mealkit.txt says version $($meta['version']), $($f.Name) downloads $url") }
        }
        foreach ($m in [regex]::Matches($cmake, '(?i)\bfind_package\s*\(\s*([A-Za-z0-9_.-]+)')) {
            $dep = $m.Groups[1].Value
            if ($systemPackages -notcontains $dep -and -not $entries[$dep.ToLowerInvariant()]) {
                $problems.Add("$($f.Name): find_package($dep) has no license entry: add third_party/$dep/mealkit.txt and its license")
            }
        }
    }
    $package = Join-Path $dir "package.json" # what npm bundles into a shipped script (devDependencies don't go in)
    if (Test-Path $package) {
        $json = Read-Text $package | ConvertFrom-Json
        if ($json.dependencies) {
            foreach ($dep in $json.dependencies.PSObject.Properties.Name) {
                if (-not $entries[$dep.ToLowerInvariant()]) { $problems.Add("$package depends on '$dep', which has no license entry") }
            }
        }
    }
}

$path = Join-Path $Root "THIRD_PARTY_NOTICES.txt"
if ($Check -and -not ((Test-Path $path) -and (Read-Text $path) -ceq $text)) {
    $problems.Add("THIRD_PARTY_NOTICES.txt is out of date: run tools/gen_notices.ps1")
}
if ($problems.Count) {
    foreach ($p in $problems) { Write-Host $p -ForegroundColor Red }
    exit 1
}
if ($Check) { Write-Host "OK notices: $count libraries" }
else {
    [IO.File]::WriteAllText($path, $text.Replace("`n", "`r`n"), $utf8)
    Write-Host "Wrote THIRD_PARTY_NOTICES.txt ($count libraries)"
}
exit 0
