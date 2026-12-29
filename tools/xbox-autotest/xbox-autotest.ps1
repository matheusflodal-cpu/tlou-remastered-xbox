<#
Installs each new build of the TLOU port on an Xbox in Developer Mode, starts it, and keeps its logs
and screenshots in "results" next to this script. Windows PowerShell 5.1 or newer.

  powershell -NoProfile -ExecutionPolicy Bypass -File xbox-autotest.ps1 -Xbox 192.168.0.10

It downloads only the pre-releases named xbox-<number> of -Repo, checks each file against the digest
GitHub publishes, and talks only to GitHub and to the console. Ctrl+C stops it. A file called
test-again.txt in this folder repeats the last build; stop.txt ends the script after the current run.
With -Play it installs the newest build if there is one, opens the game and leaves it open: the logs are
copied when the game closes, by itself or by the player, and the script ends.
With -Watch it stays open and does that each time a file called play-now.txt appears in this folder; one that
appears during a run ends it first. logs-now.txt copies the logs of the last run. Nothing starts without them.
With -LogsOnly it copies the logs of the last time the game was played, starts nothing, and ends.
The Device Portal login, if there is one, is asked for here and is not saved.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Xbox,
    [string]$Repo = 'matheusflodal-cpu/tlou-remastered-xbox',
    [int]$RunSeconds = 240,
    [int]$PollSeconds = 60,
    [string]$Api = 'https://api.github.com',
    [switch]$NoLogin,
    [switch]$LogsOnly,
    [switch]$Play,
    [switch]$Watch,
    [switch]$Once
)
$ErrorActionPreference = 'Stop'
$ShotSeconds = 20
if ($Play -or $Watch) { $RunSeconds = 8 * 3600; $ShotSeconds = 60 }
if ($Watch) { $Play = $false; $PollSeconds = 10 } elseif ($Play) { $Once = $true }
$ProgressPreference = 'SilentlyContinue'
$App = 'TLOU.UwpPort'
$Root = $PSScriptRoot
$Results = Join-Path $Root 'results'
$Work = Join-Path $Root 'work'
$Inbox = Join-Path $Root 'inbox'
$PlayNow = Join-Path $Root 'play-now.txt'
$LogsNow = Join-Path $Root 'logs-now.txt'
New-Item -ItemType Directory -Force $Results, $Work, $Inbox | Out-Null
$Utf8 = New-Object Text.UTF8Encoding($false)
$OutputEncoding = $Utf8
# Windows PowerShell puts a byte order mark before piped text otherwise, and curl takes it as an option.
try { [Console]::InputEncoding = $Utf8 } catch { }
$Portal = if ($Xbox -match '^https?://') { $Xbox.TrimEnd('/') } else { "https://${Xbox}:11443" }
$Cookies = Join-Path $Work 'cookies.txt'
$script:Login = ''
$script:Base = ''

function Say([string]$Text) {
    $line = (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + ' ' + $Text
    Write-Host $line
    [IO.File]::AppendAllText((Join-Path $Results 'autotest.log'), $line + "`r`n", $Utf8)
}

function Query($Values) {
    ($Values.GetEnumerator() | ForEach-Object { [uri]::EscapeDataString($_.Key) + '=' + [uri]::EscapeDataString([string]$_.Value) }) -join '&'
}

# One Device Portal request through curl.exe. The login goes in through standard input, never on the
# command line. The console's certificate is self-signed, hence -k.
function Portal([string]$Method, [string]$Path, $Values = @{}, [string]$OutFile = '', [string[]]$Form = @(), [int]$Seconds = 60) {
    $url = $Portal + $Path
    if ($Values.Count) { $url += '?' + (Query $Values) }
    $body = if ($OutFile) { $OutFile } else { Join-Path $Work 'response.txt' }
    Remove-Item -LiteralPath $body -ErrorAction SilentlyContinue
    $arguments = @('-s', '-k', '-X', $Method, '-m', "$Seconds", '-b', $Cookies, '-c', $Cookies, '-o', $body, '-w', '%{http_code}')
    if (Test-Path -LiteralPath $Cookies) {
        $csrf = Select-String -LiteralPath $Cookies -Pattern '\tCSRF-Token\t(\S+)' | Select-Object -Last 1
        if ($csrf) { $arguments += @('-H', ('X-CSRF-Token: ' + [uri]::UnescapeDataString($csrf.Matches[0].Groups[1].Value))) }
    }
    foreach ($file in $Form) {
        $name = [IO.Path]::GetFileName($file)
        $arguments += @('-F', "$name=@$name;type=application/octet-stream")
    }
    # Without waiting for "100 Continue": the portal can leave an upload hanging there.
    # Nor for an answer that never comes: the console installed a build in seconds and left the request
    # open for minutes. No byte either way for 20 seconds ends it; TrySend then looks at what is installed.
    if ($Form.Count) { $arguments += @('-H', 'Expect:', '--speed-limit', '1', '--speed-time', '20') }
    if ($Method -eq 'POST' -and !$Form.Count) { $arguments += @('-H', 'Content-Length: 0') }
    if ($script:Login) { $arguments += @('-K', '-') }
    $arguments += $url
    # File names without their folders: curl reads , and ; in a path as its own syntax.
    if ($Form.Count) { Push-Location -LiteralPath ([IO.Path]::GetDirectoryName($Form[0])) }
    $began = Get-Date
    try { $code = if ($script:Login) { $script:Login | & curl.exe @arguments } else { & curl.exe @arguments } } finally { if ($Form.Count) { Pop-Location } }
    $took = [int]((Get-Date) - $began).TotalSeconds
    $sent = $LASTEXITCODE
    if ($took -ge 8 -and !$OutFile) { Say "  the Xbox took $took s for $Method $Path (HTTP $code, curl $sent)" }
    $status = 0
    [void][int]::TryParse([string]$code, [ref]$status)
    $data = $null
    if (!$OutFile -and (Test-Path -LiteralPath $body)) {
        $text = [IO.File]::ReadAllText($body, $Utf8)
        if ($text.TrimStart().StartsWith('{')) { try { $data = $text | ConvertFrom-Json } catch { } }
    }
    [pscustomobject]@{ Status = $status; Data = $data; Curl = $sent }
}

function Installed {
    $bases = if ($script:Base) { @($script:Base) } else { @('/api/app/packagemanager', '/api/appx/packagemanager') }
    foreach ($base in $bases) {
        $answer = Portal GET "$base/packages" -Seconds 20
        if ($answer.Status -eq 200 -and $answer.Data) {
            $script:Base = $base
            return @($answer.Data.InstalledPackages | Where-Object { ([string]$_.PackageFullName).Split('_')[0] -eq $App }) | Select-Object -First 1
        }
        if ($answer.Status -in 401, 403) { throw "the Device Portal refused the login (HTTP $($answer.Status))" }
        if ($answer.Status -eq 0) { throw 'the Xbox did not answer' }
    }
    throw 'the Device Portal has no package list'
}

function Base64([string]$Text) { [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($Text)) }

function Running($Package) {
    $answer = Portal GET '/api/resourcemanager/processes'
    if (!$answer.Data) { return $null }
    # The comma keeps an empty list a list: no process and no answer are different things.
    return ,@($answer.Data.Processes | Where-Object { $_.PackageFullName -eq $Package.PackageFullName -and $_.IsRunning -ne $false })
}

function StopApp($Package) {
    foreach ($process in (Running $Package)) {
        if ($process) { [void](Portal DELETE '/api/taskmanager/process' @{ pid = $process.ProcessId }) }
    }
}

function StateFile($Package, [string]$Name) {
    @{ knownfolderid = 'LocalAppData'; packagefullname = $Package.PackageFullName; path = '\LocalState'; filename = $Name }
}

# What the picture probe wrote (LB + RB + D-pad down in the game), when there is one.
function CopyProbe($Package, [string]$Folder) {
    $file = Join-Path $Folder 'probe.bin'
    $from = StateFile $Package 'probe.bin'
    $from.path = '\LocalState\user'
    try {
        $answer = Portal GET '/api/filesystem/apps/file' $from $file -Seconds 900
        if ($answer.Status -eq 200 -and $answer.Curl -eq 0) {
            Say 'probe.bin copied'
            [void](Portal DELETE '/api/filesystem/apps/file' $from)
            return
        }
    } catch { }
    Remove-Item -LiteralPath $file -ErrorAction SilentlyContinue
}

# The version just sent is the one installed.
function HasVersion([string]$FileName) {
    if ($FileName -notmatch '_(\d+\.\d+\.\d+\.\d+)_') { return $false }
    $version = $Matches[1]
    try { $package = Installed } catch { return $false }
    return [bool]($package -and ([string]$package.PackageFullName).Split('_')[1] -eq $version)
}

function TrySend([string[]]$Files) {
    $answer = Portal POST "$script:Base/package" @{ package = [IO.Path]::GetFileName($Files[0]) } '' $Files 600
    if ($answer.Status -notin 200, 202, 204 -and $answer.Curl -eq 28) { Say '  sent; the Xbox gave no answer, looking at what is installed' }
    elseif ($answer.Status -notin 200, 202, 204) { Say "  install request: HTTP $($answer.Status), curl $($answer.Curl)"; return $false }
    $limit = (Get-Date).AddMinutes(5)
    while ((Get-Date) -lt $limit) {
        Start-Sleep -Seconds 2
        if (HasVersion ([IO.Path]::GetFileName($Files[0]))) { return $true }
        $state = Portal GET "$script:Base/state" -Seconds 10
        if ($state.Status -eq 200 -and $state.Data) {
            if ($state.Data.Success -eq $false) { Say "  install failed: $($state.Data.CodeText) $($state.Data.Reason)"; return $false }
            return $true
        }
    }
    Say '  install: no result after 5 minutes'
    return $false
}

# Right after an installation the portal can still list the previous version for a while.
# The console goes on listing the old version for minutes after the new one is there and runs. The new one's
# names follow from the old one's: it is taken as installed once the console opens its folder.
function NewNames($Before, [string]$Version) {
    if (!$Before -or !$Version) { return $null }
    $old = ([string]$Before.PackageFullName).Split('_')
    if ($old.Count -lt 5) { return $null }
    $old[1] = $Version
    $after = $Before | Select-Object *
    $after.PackageFullName = $old -join '_'
    return $after
}
function InstalledVersion([string]$FileName, $Before = $null) {
    $version = if ($FileName -match '_(\d+\.\d+\.\d+\.\d+)_') { $Matches[1] } else { '' }
    foreach ($try in 1..150) {
        $package = Installed
        if ($package -and (!$version -or ([string]$package.PackageFullName).Split('_')[1] -eq $version)) { return $package }
        $guess = NewNames $Before $version
        if ($guess -and $try -ge 2) {
            $look = StateFile $guess 'app.log'
            $look.Remove('filename')
            $folder = Portal GET '/api/filesystem/apps/files' $look -Seconds 10
            if ($folder.Status -eq 200) { Say '  installed (the list of apps is not up to date yet)'; return $guess }
        }
        Start-Sleep -Seconds 2
    }
    throw "version $version does not show up as installed"
}

function InstallBuild([string]$Folder) {
    $main = Get-ChildItem -LiteralPath $Folder -File | Where-Object { $_.Name -match '^TLOU.*\.(msix|appx)$' } | Select-Object -First 1
    if (!$main) { throw 'the build has no package' }
    $others = @(Get-ChildItem -LiteralPath $Folder -File | Where-Object { $_.Name -match '\.(msix|appx)$' -and $_.Name -ne $main.Name })
    $files = @($main.FullName) + @($others | ForEach-Object { $_.FullName })
    $before = Installed
    if ($before) { StopApp $before }
    # The installed version is never removed here: that would take the player's saves with it.
    foreach ($try in 1..4) {
        $began = Get-Date
        $ok = TrySend $files
        Say "  sent in $([int]((Get-Date) - $began).TotalSeconds) s"
        if ($ok) { return (InstalledVersion $main.Name $before) }
        Start-Sleep -Seconds 10
    }
    throw 'the build could not be installed'
}

# The logs of the last run, into a folder; true when boot.log came whole.
function CopyLogs($Package, [string]$Folder) {
    $whole = $false
    try {
        [void](Portal GET '/')
        foreach ($name in 'app.log', 'boot.log') {
            $file = Join-Path $Folder $name
            $answer = Portal GET '/api/filesystem/apps/file' (StateFile $Package $name) $file
            $whole = $answer.Status -eq 200 -and $answer.Curl -eq 0
            # The console gave half of a log with no error: copied again until two copies are as long.
            foreach ($try in 1..5) {
                if (!$whole) { break }
                $size = (Get-Item -LiteralPath $file).Length
                Start-Sleep -Seconds 2
                $answer = Portal GET '/api/filesystem/apps/file' (StateFile $Package $name) $file
                $whole = $answer.Status -eq 200 -and $answer.Curl -eq 0
                if ($whole -and (Get-Item -LiteralPath $file).Length -eq $size) { break }
            }
            if (!$whole) { Remove-Item -LiteralPath $file -ErrorAction SilentlyContinue }
        }
    } catch { $whole = $false }
    if ($whole) { CopyProbe $Package $Folder }
    return $whole
}

function TestBuild([string]$Tag, [string]$Folder) {
    $out = Join-Path $Results ($Tag + '_' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    New-Item -ItemType Directory -Force $out | Out-Null
    $summary = [ordered]@{ tag = $Tag; started = (Get-Date).ToString('s'); outcome = 'error'; seconds = 0; package = ''; note = '' }
    $package = $null
    $script:Started = $false
    try {
        if ($Folder) { Say "$Tag installing"; $package = InstallBuild $Folder } else { $package = Installed }
        if (!$package) { throw 'the app is not installed' }
        $summary.package = $package.PackageFullName
        StopApp $package
        # Logs of this run only; autoplay.txt makes the app press Play by itself.
        # The last run's logs are kept here first: after a freeze nothing may have copied them.
        $kept = Join-Path $Results ('before_' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
        New-Item -ItemType Directory -Force $kept | Out-Null
        if (!(CopyLogs $package $kept)) { Remove-Item -LiteralPath $kept -Recurse -Force -ErrorAction SilentlyContinue }
        foreach ($name in 'app.log', 'boot.log') { [void](Portal DELETE '/api/filesystem/apps/file' (StateFile $package $name)) }
        $flag = Join-Path $Work 'autoplay.txt'
        [IO.File]::WriteAllText($flag, 'play', $Utf8)
        $query = StateFile $package 'autoplay.txt'
        $query.extract = 'false'
        $sent = Portal POST '/api/filesystem/apps/file' $query '' @($flag)
        if ($sent.Status -notin 200, 201, 204) { throw "autoplay.txt could not be sent (HTTP $($sent.Status))" }
        $launch = Portal POST '/api/taskmanager/app' @{ appid = (Base64 $package.PackageRelativeId); package = (Base64 $package.PackageFullName) }
        if ($launch.Status -notin 200, 202, 204) { throw "the app could not be started (HTTP $($launch.Status))" }
        Say "$Tag started"
        $script:Started = $true
        $start = Get-Date
        $shot = 0
        $seen = $false
        $summary.outcome = 'still running'
        while (((Get-Date) - $start).TotalSeconds -lt $RunSeconds) {
            Start-Sleep -Seconds 5
            $elapsed = [int]((Get-Date) - $start).TotalSeconds
            if ($Watch -and (Test-Path -LiteralPath $PlayNow)) { $summary.outcome = 'ended by play-now.txt'; break }
            $processes = Running $package
            if ($null -ne $processes) {
                if (@($processes).Count) { $seen = $true }
                elseif ($seen -or $elapsed -gt 30) { $summary.outcome = 'closed by itself'; break }
            }
            # Each picture holds the game for half a second: none while somebody plays.
            if (!$Play -and !$Watch -and $elapsed -ge $shot * $ShotSeconds) {
                [void](Portal GET '/ext/screenshot' @{ download = 'true' } (Join-Path $out ('screen-{0:000}s.png' -f $elapsed)))
                $shot++
            }
        }
        $summary.seconds = [int]((Get-Date) - $start).TotalSeconds
    } catch {
        $summary.note = $_.Exception.Message
        Say "$Tag error: $($summary.note)"
    }
    if ($package) {
        try {
            # The console may be frozen or restarting: its logs are waited for.
            $copied = CopyLogs $package $out
            if (!$copied) { Say 'the Xbox does not answer: restart it into Dev Mode and leave this window open, the logs are copied by themselves (up to 15 minutes)' }
            for ($try = 0; !$copied -and $try -lt 90; $try++) {
                Start-Sleep -Seconds 10
                $copied = CopyLogs $package $out
            }
            Say $(if ($copied) { "logs saved in $out" } else { 'the logs could not be copied; use -LogsOnly before playing again' })
            StopApp $package
            [void](Portal DELETE '/api/filesystem/apps/file' (StateFile $package 'autoplay.txt'))
        } catch { Say "$Tag cleanup: $($_.Exception.Message)" }
    }
    # Written last: its presence means the run's folder is complete.
    [IO.File]::WriteAllText((Join-Path $out 'summary.json'), ($summary | ConvertTo-Json), $Utf8)
    Say "$Tag finished: $($summary.outcome), $($summary.seconds) s"
}

function NewestBuild {
    $listing = Join-Path $Work 'releases.json'
    $code = & curl.exe -s -L --connect-timeout 10 -m 20 -H 'Accept: application/vnd.github+json' -A 'tlou-xbox-autotest' -o $listing -w '%{http_code}' "$Api/repos/$Repo/releases?per_page=20"
    if ($code -ne '200') { Say "GitHub: HTTP $code, curl $LASTEXITCODE; trying again later"; return $null }
    $parsed = [IO.File]::ReadAllText($listing, $Utf8) | ConvertFrom-Json
    $parsed | ForEach-Object { $_ } | Where-Object { $_.tag_name -match '^xbox-\d+$' } |
        Sort-Object { [int]($_.tag_name -replace '\D') } -Descending | Select-Object -First 1
}

function GetBuild($Release) {
    $asset = @($Release.assets | Where-Object { $_.name -like 'tlou-uwp-xbox-*.zip' }) | Select-Object -First 1
    if (!$asset) { throw 'the release has no package' }
    $zip = Join-Path $Work 'build.zip'
    $folder = Join-Path $Work 'build'
    # A connection that stalls (under 20 KB/s for 20 s) is dropped and tried again.
    foreach ($try in 1..6) {
        $code = & curl.exe -s -L --connect-timeout 20 --speed-limit 20000 --speed-time 20 -m 600 -o $zip -w '%{http_code}' $asset.browser_download_url
        if ($LASTEXITCODE -eq 0 -and $code -eq '200') { break }
        Say "  download attempt $try failed (HTTP $code, curl $LASTEXITCODE)"
        if ($try -eq 6) { throw 'the build could not be downloaded' }
        Start-Sleep -Seconds 5
    }
    $hash = 'sha256:' + (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLower()
    if ($hash -ne $asset.digest) { throw 'the download does not match the digest GitHub published' }
    Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
    Expand-Archive -LiteralPath $zip -DestinationPath $folder
    return $folder
}

# A build delivered to this PC directly: xbox-<number>.zip, and its SHA-256 in xbox-<number>.sha256 (written
# last, so a zip still being copied is not taken).
function InboxBuild {
    $newest = Get-ChildItem -LiteralPath $Inbox -Filter 'xbox-*.sha256' | Where-Object { $_.BaseName -match '^xbox-\d+$' } |
        Sort-Object { [int]($_.BaseName -replace '\D') } -Descending | Select-Object -First 1
    if (!$newest) { return $null }
    $zip = Join-Path $Inbox ($newest.BaseName + '.zip')
    $want = [IO.File]::ReadAllText($newest.FullName).Trim().ToLower()
    if (!(Test-Path -LiteralPath $zip) -or (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLower() -ne $want) { return $null }
    $folder = Join-Path $Work 'build'
    Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
    Expand-Archive -LiteralPath $zip -DestinationPath $folder
    Get-ChildItem -LiteralPath $Inbox -Filter 'xbox-*' | Remove-Item -Force
    [pscustomobject]@{ Tag = $newest.BaseName; Folder = $folder }
}

# Keeps the PC awake while this window is open (closing the lid can still suspend it).
if ($env:OS -eq 'Windows_NT') {
    $power = Add-Type -PassThru -Name Power -Namespace Autotest -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint flags);'
    [void]$power::SetThreadExecutionState([uint32]2147483649)
    # A click in the window starts a text selection, and that freezes the script until a key is pressed.
    try {
        $console = Add-Type -PassThru -Name Window -Namespace Autotest -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern IntPtr GetStdHandle(int which);
[DllImport("kernel32.dll")] public static extern bool GetConsoleMode(IntPtr handle, out uint mode);
[DllImport("kernel32.dll")] public static extern bool SetConsoleMode(IntPtr handle, uint mode);
'@
        $handle = $console::GetStdHandle(-10)
        $mode = [uint32]0
        if ($console::GetConsoleMode($handle, [ref]$mode)) { [void]$console::SetConsoleMode($handle, (($mode -bor 0x80) -band 0xFFFFFFBF)) }
    } catch { Write-Host 'Do not click inside this window: it pauses the script.' }
}
if (!$NoLogin) {
    $user = Read-Host 'Device Portal user name (Enter if it has no login)'
    if ($user) {
        $secret = (New-Object Net.NetworkCredential('', (Read-Host 'Password' -AsSecureString))).Password
        $script:Login = 'user = "' + (($user + ':' + $secret) -replace '\\', '\\' -replace '"', '\"') + '"'
        $secret = $null
    }
}
Remove-Item -LiteralPath $Cookies -ErrorAction SilentlyContinue
[void](Portal GET '/')
$found = Installed
Say ("connected to the Xbox; " + $(if ($found) { "installed: $($found.PackageFullName)" } else { 'the app is not installed yet' }))
function CopyPlayed($Package) {
    if (!$Package) { Say 'no app, no logs'; return }
    $out = Join-Path $Results ('played_' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    New-Item -ItemType Directory -Force $out | Out-Null
    foreach ($name in 'app.log', 'boot.log') {
        $file = Join-Path $out $name
        $answer = Portal GET '/api/filesystem/apps/file' (StateFile $Package $name) $file
        if ($answer.Status -eq 200) { Say "$name copied" } else { Remove-Item -LiteralPath $file -ErrorAction SilentlyContinue; Say "$name not copied (HTTP $($answer.Status))" }
    }
    CopyProbe $Package $out
    Say "logs saved in $out"
}
if ($LogsOnly) { CopyPlayed $found; return }
if ($Watch) {
    # Requests left from before this window was opened are not carried out.
    Remove-Item -LiteralPath $PlayNow, $LogsNow -Force -ErrorAction SilentlyContinue
    Say 'watching: leave this window open'
}
$lastFile = Join-Path $Work 'last-tag.txt'
while ($true) {
    $asked = $false
    try {
        if ($Watch) {
            [IO.File]::WriteAllText((Join-Path $Results 'watching.txt'), (Get-Date).ToString('s'), $Utf8)
            if (Test-Path -LiteralPath $LogsNow) {
                Remove-Item -LiteralPath $LogsNow -Force
                CopyPlayed (Installed)
            }
            $asked = Test-Path -LiteralPath $PlayNow
            if ($asked) { Remove-Item -LiteralPath $PlayNow -Force }
        }
        if (!$Watch -or $asked) {
        $again = Join-Path $Root 'test-again.txt'
        $last = if (Test-Path -LiteralPath $lastFile) { [IO.File]::ReadAllText($lastFile).Trim() } else { '' }
        $local = InboxBuild
        $release = if ($local) { $null } else { NewestBuild }
        if ($local) {
            Say "$($local.Tag) taken from the inbox"
            TestBuild $local.Tag $local.Folder
            if ($script:Started) { [IO.File]::WriteAllText($lastFile, $local.Tag, $Utf8) }
        } elseif ($release -and [int]($release.tag_name -replace '\D') -gt [int]('0' + ($last -replace '\D'))) {
            Say "$($release.tag_name) downloading"
            $folder = GetBuild $release
            $script:Tries = if ($script:TriedTag -eq $release.tag_name) { $script:Tries + 1 } else { 1 }
            $script:TriedTag = $release.tag_name
            TestBuild $release.tag_name $folder
            if ($script:Started -or $script:Tries -ge 3) { [IO.File]::WriteAllText($lastFile, $release.tag_name, $Utf8) }
        } elseif ($Play -or $asked -or (Test-Path -LiteralPath $again)) {
            Remove-Item -LiteralPath $again -ErrorAction SilentlyContinue
            TestBuild $(if ($last) { $last } else { 'installed' }) ''
        }
        }
    } catch { Say "error: $($_.Exception.Message)" }
    if ($Once -or (Test-Path -LiteralPath (Join-Path $Root 'stop.txt'))) { Say 'stopped'; break }
    Start-Sleep -Seconds $PollSeconds
}
