param(
    [Parameter(Mandatory)][string] $OutputDirectory
)

$ErrorActionPreference = 'Stop'
$sdkVersion = '2.7.0'
$packages = [ordered]@{
    'microsoft.windowsappsdk.foundation' = $sdkVersion
    'microsoft.windowsappsdk.interactiveexperiences' = $sdkVersion
    'microsoft.windowsappsdk.winui' = $sdkVersion
    'microsoft.windowsappsdk.dwrite' = $sdkVersion
    'microsoft.web.webview2' = '1.0.3719.77'
    'microsoft.windows.cppwinrt' = '2.0.250303.1'
    'microsoft.vcrtforwarders.140' = '1.1.0'
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$cache = Join-Path $OutputDirectory 'packages'
$runtime = Join-Path $OutputDirectory 'runtime'
$null = New-Item -ItemType Directory -Force $cache, $runtime
$roots = @{}
foreach ($id in $packages.Keys) {
    $version = $packages[$id]
    $root = Join-Path $cache "$id.$version"
    if (!(Test-Path (Join-Path $root '.extracted'))) {
        $archive = Join-Path $cache "$id.$version.nupkg"
        Write-Host "Restoring $id $version"
        & curl.exe --fail --silent --show-error --location --retry 2 --connect-timeout 20 --max-time 180 --output $archive "https://api.nuget.org/v3-flatcontainer/$id/$version/$id.$version.nupkg"
        if ($LASTEXITCODE -ne 0) { throw "NuGet download failed for $id." }
        $null = New-Item -ItemType Directory -Force $root
        & tar.exe -xf $archive -C $root
        if ($LASTEXITCODE -ne 0) { throw "NuGet extraction failed for $id." }
        $null = New-Item -ItemType File -Force (Join-Path $root '.extracted')
        Remove-Item -LiteralPath $archive
    }
    $roots[$id] = $root
}

$sdkRoot = $env:WindowsSdkDir
if (!$sdkRoot) {
    $sdkRoot = (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows Kits\Installed Roots').KitsRoot10
}
$metadataRoot = Join-Path $sdkRoot 'UnionMetadata'
$platform = $env:WindowsSDKVersion -replace '[\\/]$', ''
if (!$platform) {
    $platform = (Get-ChildItem $metadataRoot -Directory |
        Where-Object { $_.Name -match '^\d+(\.\d+){3}$' -and (Test-Path (Join-Path $_.FullName 'Windows.winmd')) } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
}
$windowsMetadata = Join-Path $metadataRoot "$platform/Windows.winmd"
if (!(Test-Path $windowsMetadata)) { throw "Windows SDK metadata is missing: $windowsMetadata" }

$metadata = @()
$servers = [ordered]@{}
$proxies = @()
$licenses = Join-Path $runtime 'licenses'
$null = New-Item -ItemType Directory -Force $licenses
foreach ($id in $packages.Keys) {
    $root = $roots[$id]
    $license = Get-ChildItem $root -File -Filter 'license*' | Select-Object -First 1
    if ($license) {
        Copy-Item -LiteralPath $license.FullName -Destination (Join-Path $licenses "$id$($license.Extension)")
    }
    if (!$id.StartsWith('microsoft.windowsappsdk.')) { continue }
    $metadata += Get-ChildItem "$root/metadata" -Filter '*.winmd' -File -ErrorAction SilentlyContinue
    $metadata += Get-ChildItem "$root/metadata/10.0.18362.0" -Filter '*.winmd' -File -ErrorAction SilentlyContinue
    $payload = Join-Path $root 'runtimes-framework/win-x64/native'
    if (Test-Path $payload) {
        Copy-Item -Path "$payload/*" -Destination $runtime -Recurse -Force
    }
    $fragment = Join-Path $root 'runtimes-framework/package.appxfragment'
    if (!(Test-Path $fragment)) { continue }
    $xml = [xml](Get-Content -Raw -LiteralPath $fragment)
    $ns = [Xml.XmlNamespaceManager]::new($xml.NameTable)
    $ns.AddNamespace('a', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10')
    foreach ($server in $xml.SelectNodes('//a:InProcessServer', $ns)) {
        $library = $server.SelectSingleNode('./a:Path', $ns).InnerText
        if (!$servers.Contains($library)) { $servers[$library] = @() }
        $servers[$library] += $server.SelectNodes('./a:ActivatableClass', $ns)
    }
    $proxies += $xml.SelectNodes('//a:ProxyStub', $ns)
}
$forwarders = $roots['microsoft.vcrtforwarders.140']
Copy-Item "$forwarders/runtimes/win-x64/native/release/*.dll" $runtime -Force
$redist = $env:VCToolsRedistDir
if (!$redist) { throw 'Run the build from the x64 Visual Studio developer environment.' }
$crt = Get-ChildItem (Join-Path $redist 'x64') -Directory -Filter 'Microsoft.VC*.CRT' |
    Select-Object -First 1
if (!$crt) { throw 'The x64 Visual C++ Redistributable files are missing.' }
Copy-Item "$($crt.FullName)/*.dll" $runtime -Force

# 为非打包应用生成资源索引，供 WinUI 查找主题和控件模板。
$makepri = Join-Path $sdkRoot "bin/$platform/x64/makepri.exe"
$priInput = Join-Path $OutputDirectory 'pri-input'
$null = New-Item -ItemType Directory -Force $priInput
Get-ChildItem $runtime -Filter '*.pri' -File | Where-Object Name -ne 'resources.pri' |
    Copy-Item -Destination $priInput -Force
$priConfig = Join-Path $OutputDirectory 'pri.config.xml'
& $makepri createconfig /cf $priConfig /dq en-US /o
if ($LASTEXITCODE -ne 0) { throw 'MakePri configuration failed.' }
$index = [xml](Get-Content -Raw $priConfig)
$null = $index.DocumentElement.RemoveChild($index.resources.packaging)
$index.Save($priConfig)
& $makepri new /pr $priInput /cf $priConfig /of (Join-Path $runtime 'resources.pri') /o
if ($LASTEXITCODE -ne 0) { throw 'WinUI resource index generation failed.' }

# 将 SDK 组件的 WinRT 注册转换为非打包应用的清单。
$manifest = Join-Path $OutputDirectory 'WinUI.manifest'
$writerSettings = [Xml.XmlWriterSettings]::new()
$writerSettings.Indent = $true
$manifestStream = [IO.File]::Create($manifest)
$writer = [Xml.XmlWriter]::Create([IO.Stream]$manifestStream, $writerSettings)
$asm = 'urn:schemas-microsoft-com:asm.v3'
$winrt = 'urn:schemas-microsoft-com:winrt.v1'
try {
    $writer.WriteStartElement('assembly', 'urn:schemas-microsoft-com:asm.v1')
    $writer.WriteAttributeString('manifestVersion', '1.0')
    foreach ($entry in $servers.GetEnumerator()) {
        $writer.WriteStartElement('file', $asm)
        $writer.WriteAttributeString('name', $entry.Key)
        foreach ($type in $entry.Value) {
            $writer.WriteStartElement('activatableClass', $winrt)
            $writer.WriteAttributeString('name', $type.ActivatableClassId)
            $writer.WriteAttributeString('threadingModel', 'both')
            $writer.WriteEndElement()
        }
        $writer.WriteEndElement()
    }
    foreach ($proxy in $proxies) {
        if (!(Test-Path (Join-Path $runtime ([string]$proxy.Path)))) { continue }
        $writer.WriteStartElement('file', $asm)
        $writer.WriteAttributeString('name', $proxy.Path)
        $writer.WriteStartElement('comClass', $asm)
        $writer.WriteAttributeString('clsid', "{$($proxy.ClassId)}")
        $writer.WriteEndElement()
        foreach ($interface in $proxy.Interface) {
            $writer.WriteStartElement('comInterfaceProxyStub', $asm)
            $writer.WriteAttributeString('name', $interface.Name)
            $writer.WriteAttributeString('iid', "{$($interface.InterfaceId)}")
            $writer.WriteEndElement()
        }
        $writer.WriteEndElement()
    }
    $writer.WriteEndElement()
} finally {
    $writer.Dispose()
    $manifestStream.Dispose()
}

$headers = Join-Path $OutputDirectory 'projection'
$cppwinrt = Join-Path $roots['microsoft.windows.cppwinrt'] 'bin/cppwinrt.exe'
$webview = $roots['microsoft.web.webview2']
$metadata += Get-ChildItem $webview -Recurse -Filter 'Microsoft.Web.WebView2.Core.winmd' -File |
    Select-Object -First 1
$references = @($metadata | ForEach-Object FullName)
Write-Host 'Generating C++/WinRT projections'
& $cppwinrt -input $windowsMetadata $references -output $headers
if ($LASTEXITCODE -ne 0) { throw 'C++/WinRT projection failed.' }

$foundation = $roots['microsoft.windowsappsdk.foundation'] -replace '\\', '/'
$experiences = $roots['microsoft.windowsappsdk.interactiveexperiences'] -replace '\\', '/'
@"
set(WINUI_FOUNDATION "$foundation")
set(WINUI_EXPERIENCES "$experiences")
"@ | Set-Content -Encoding UTF8 (Join-Path $OutputDirectory 'packages.cmake')
