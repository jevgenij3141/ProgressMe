param(
    [string]$MsysPrefix = 'C:\msys64\ucrt64',
    [string]$Executable = (Join-Path $PSScriptRoot '..\build-windows\ProgressMe.exe')
)

$ErrorActionPreference = 'Stop'
$runtime = (Resolve-Path -LiteralPath $MsysPrefix).Path
$executablePath = (Resolve-Path -LiteralPath $Executable).Path
$dist = Join-Path $PSScriptRoot '..\dist'
$name = 'Progress-Me-1.2.0-Windows-x64'
$stage = Join-Path ([System.IO.Path]::GetTempPath()) "pme-package-$([guid]::NewGuid())"
$root = Join-Path $stage $name
$bin = Join-Path $root 'bin'
$toolsPath = Join-Path $runtime 'bin'
$objdump = Join-Path $toolsPath 'objdump.exe'
$schemaCompiler = Join-Path $toolsPath 'glib-compile-schemas.exe'
$null = New-Item -ItemType Directory -Force -Path $bin, $dist

try {
    $queue = [System.Collections.Generic.Queue[string]]::new()
    $copied = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    Copy-Item -LiteralPath $executablePath -Destination (Join-Path $bin 'ProgressMe.exe')
    $queue.Enqueue($executablePath)
    $gdbus = Join-Path $toolsPath 'gdbus.exe'
    Copy-Item -LiteralPath $gdbus -Destination $bin
    $queue.Enqueue($gdbus)
    $moduleBase = 'lib\gdk-pixbuf-2.0\2.10.0'
    $moduleDir = Join-Path $root "$moduleBase\loaders"
    $null = New-Item -ItemType Directory -Force -Path $moduleDir
    $svgLoader = Join-Path $runtime "$moduleBase\loaders\libpixbufloader-svg.dll"
    Copy-Item -LiteralPath $svgLoader -Destination $moduleDir
    $queue.Enqueue($svgLoader)
    $installedCache = Get-Content -Raw -LiteralPath (Join-Path $runtime "$moduleBase\loaders.cache")
    $svgEntry = ($installedCache -split '\r?\n\r?\n') |
        Where-Object { $_ -match '(?m)^"lib.*libpixbufloader-svg\.dll"' }
    if (!$svgEntry) { throw 'The GTK SVG image loader is missing from the module cache.' }
    Set-Content -Encoding ascii -LiteralPath (Join-Path $root "$moduleBase\loaders.cache") -Value ($svgEntry + "`n")
    while ($queue.Count) {
        $pe = $queue.Dequeue()
        $imports = & $objdump -p $pe
        if ($LASTEXITCODE -ne 0) { throw "Cannot inspect $pe" }
        foreach ($import in $imports) {
            if ($import -notmatch 'DLL Name:\s*(\S+)' ) { continue }
            $dll = $Matches[1]
            if (-not $copied.Add($dll)) { continue }
            $local = Join-Path $toolsPath $dll
            if (Test-Path -LiteralPath $local) {
                Copy-Item -LiteralPath $local -Destination $bin
                $queue.Enqueue($local)
            } elseif ($dll -notmatch '^(api|ext)-ms-win-' -and
                      -not (Test-Path -LiteralPath (Join-Path "$env:SystemRoot\System32" $dll))) {
                throw "Missing runtime library $dll, imported by $pe"
            }
        }
    }

    $schemaPath = Join-Path $root 'share\glib-2.0\schemas'
    $iconsPath = Join-Path $root 'share\icons'
    $null = New-Item -ItemType Directory -Force -Path $schemaPath, $iconsPath
    Get-ChildItem (Join-Path $runtime 'share\glib-2.0\schemas') -Filter 'org.gtk.gtk4.*.gschema.xml' |
        Copy-Item -Destination $schemaPath
    & $schemaCompiler --strict $schemaPath
    if ($LASTEXITCODE -ne 0) { throw 'Cannot compile GTK settings schemas.' }
    foreach ($theme in 'Adwaita', 'hicolor') {
        Copy-Item -LiteralPath (Join-Path $runtime "share\icons\$theme") -Destination $iconsPath -Recurse
    }
    Copy-Item -LiteralPath (Join-Path $runtime 'share\licenses') -Destination (Join-Path $root 'licenses') -Recurse
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\assets\ui\ATTRIBUTION.txt') -Destination $root
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\README.md') -Destination $root
    Compress-Archive -LiteralPath $root -DestinationPath (Join-Path $dist "$name.zip") -Force
} finally {
    $absoluteStage = (Resolve-Path -LiteralPath $stage).Path
    $tempRoot = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath())
    if ($absoluteStage.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -and
        (Split-Path $absoluteStage -Leaf) -match '^pme-package-[0-9a-f-]{36}$') {
        Remove-Item -LiteralPath $absoluteStage -Recurse -Force
    }
}
