using System.Runtime.InteropServices;
using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Options;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;
using MultiSeat.Service.Configuration;
using MultiSeat.Service.Sessions;

namespace MultiSeat.Service.SteamShim;

/// <summary>What one pass of the relay did with a command it found.</summary>
internal enum RelayOutcome
{
    /// <summary>There was no command, or it was empty.</summary>
    NothingToRelay,
    /// <summary>The command is not a plain <c>steam.exe</c> command line, so it was left alone.</summary>
    NotACommand,
    /// <summary>The value is the one already dealt with, and no plain <c>steam.exe</c> has just run: a write to some other value woke the watch.</summary>
    Unchanged,
    /// <summary>A plain Steam has been running for a while and takes its own commands.</summary>
    LeftToPlainSteam,
    /// <summary>No single account could be named as the one that asked.</summary>
    Unattributed,
    /// <summary>The account that asked has no isolated Steam to hand the command to.</summary>
    NoIsolatedSteam,
    /// <summary>The launcher is missing, or it ran and failed.</summary>
    Failed,
    /// <summary>The command was handed to the isolated Steam and cleared.</summary>
    Relayed,
}

/// <summary>Reads the command line a plain <c>steam.exe</c> leaves in <c>TempAppCmdLine</c>.</summary>
internal static class StrandedSteamCommand
{
    /// <summary>Steam writes a command line, not a book. Anything longer is not one.</summary>
    internal const int MaxTailLength = 2048;

    /// <summary>
    /// Splits <c>"C:\...\steam.exe" -silent steam://rungameid/1</c> into the program and the arguments.
    /// Steam drops the quotes round each argument when it stores the line, so the arguments are kept
    /// as one string and handed on as written. False when it is not a <c>steam.exe</c> line, has no
    /// arguments (nothing to hand over), or holds anything that is not printable text.
    /// </summary>
    internal static bool TryParse(string? raw, out string exePath, out string tail)
    {
        exePath = tail = string.Empty;
        if (string.IsNullOrWhiteSpace(raw)) return false;
        raw = raw.Trim();
        if (raw.Any(char.IsControl)) return false;

        string rest;
        if (raw[0] == '"')
        {
            var close = raw.IndexOf('"', 1);
            if (close < 2) return false;
            exePath = raw[1..close];
            rest = raw[(close + 1)..];
        }
        else
        {
            var space = raw.IndexOf(' ');
            exePath = space < 0 ? raw : raw[..space];
            rest = space < 0 ? string.Empty : raw[space..];
        }

        if (!string.Equals(Path.GetFileName(exePath), "steam.exe", StringComparison.OrdinalIgnoreCase)) return false;
        tail = rest.Trim();
        return tail.Length is > 0 and <= MaxTailLength;
    }
}

/// <summary>
/// Hands a launch on to the isolated Steam when a plain <c>steam.exe</c> has stranded it.
///
/// A launcher such as Playnite runs <c>steam.exe</c> by its path, with the game on the command line.
/// That process is not the shim, so it has no hook. It reads <c>SteamPID</c> from the machine-wide key,
/// which isolation keeps at zero, finds no Steam to talk to, writes its command to
/// <c>TempAppCmdLine</c> in the same key and exits within a few seconds. The isolated Steam reads its
/// own account's key, so nothing ever picks the command up and the game never starts (issue #150).
///
/// This waits for that value to change, works out which account's <c>steam.exe</c> wrote it, and runs
/// <c>MultiSeat.SteamLauncher.exe --forward</c> in that account's session, the way the shim does for a
/// <c>steam://</c> link. It then clears the value. It acts only on a change after it started, never on
/// a value left from earlier. <see cref="UnisolatedSteamWatch"/> cannot do this: it scans every 30 s
/// and judges only a process older than 8 s, and this one is gone in under 3.
/// </summary>
public sealed partial class SteamStrandedLaunchRelay : BackgroundService
{
    private const string SteamKey = @"SOFTWARE\Valve\Steam";   // read through the 32-bit view: Steam's keys sit under WOW6432Node
    private const string CommandValue = "TempAppCmdLine";
    private const uint RegNotifyChangeLastSet = 0x00000004;
    private static readonly TimeSpan Settle = TimeSpan.FromSeconds(8);
    private static readonly TimeSpan HandOverTimeout = TimeSpan.FromSeconds(20);

    private readonly ILogger<SteamStrandedLaunchRelay> _logger;
    private readonly MultiSeatOptions _options;

    // What TempAppCmdLine held the last time the relay looked. Steam's key holds many values and any write
    // to any of them wakes the watch, so a command is acted on only when it is new, or when a plain steam.exe
    // has just run (the same line written again). A line that was declined or failed stays in the key and
    // must not be run later, on an unrelated write.
    private string? _lastSeen;

    public SteamStrandedLaunchRelay(
        ILogger<SteamStrandedLaunchRelay> logger,
        IOptions<MultiSeatOptions> options,
        ProcessInjector injector)
        : this(logger, options, (session, exe, args, ct) =>
            injector.RunInSessionAsync(session, exe, args, (int)HandOverTimeout.TotalMilliseconds, ct))
    {
    }

    internal SteamStrandedLaunchRelay(
        ILogger<SteamStrandedLaunchRelay> logger,
        IOptions<MultiSeatOptions> options,
        Func<uint, string, string, CancellationToken, Task<int>> runInSession)
    {
        _logger = logger;
        _options = options.Value;
        Processes = UnisolatedSteamWatch.ReadProcesses;
        ReadCommand = ReadCommandFromRegistry;
        ClearCommand = ClearCommandInRegistry;
        RunInSession = runInSession;
        FileExists = File.Exists;
    }

    // Tests replace these; the service reads the real machine.
    internal Func<IEnumerable<SteamProcessInfo>> Processes { get; set; }
    internal Func<string?> ReadCommand { get; set; }
    internal Action ClearCommand { get; set; }
    internal Func<uint, string, string, CancellationToken, Task<int>> RunInSession { get; set; }
    internal Func<string, bool> FileExists { get; set; }

    /// <summary>Opens the key to watch. The service watches Steam's machine-wide key; a test points this at a key of its own.</summary>
    internal Func<RegistryKey?> OpenWatchedKey { get; set; } = OpenSteamKey;

    [LibraryImport("advapi32.dll")]
    private static partial int RegNotifyChangeKeyValue(
        SafeRegistryHandle key,
        [MarshalAs(UnmanagedType.Bool)] bool watchSubtree,
        uint filter,
        SafeWaitHandle waitEvent,
        [MarshalAs(UnmanagedType.Bool)] bool asynchronous);

    protected override async Task ExecuteAsync(CancellationToken stoppingToken)
    {
        if (!_options.SteamIsolationEnabled || !_options.SteamShimEnabled || !_options.SteamStrandedLaunchRelayEnabled)
        {
            _logger.LogInformation("Steam isolation, the shim or the stranded-launch relay is off, so the relay is idle.");
            return;
        }

        try
        {
            while (!stoppingToken.IsCancellationRequested)
            {
                try
                {
                    await WatchAsync(stoppingToken).ConfigureAwait(false);
                }
                catch (OperationCanceledException) when (stoppingToken.IsCancellationRequested)
                {
                    return;
                }
                catch (Exception ex)
                {
                    // Steam not installed yet, the key gone, access denied: look again in a minute.
                    _logger.LogDebug(ex, "The Steam command watch stopped; it tries again in a minute.");
                }

                await Task.Delay(TimeSpan.FromMinutes(1), stoppingToken).ConfigureAwait(false);
            }
        }
        catch (OperationCanceledException)
        {
            // stopping
        }
    }

    private async Task WatchAsync(CancellationToken ct)
    {
        using var key = OpenWatchedKey()
            ?? throw new InvalidOperationException("Steam's registry key does not exist.");
        using var changed = new ManualResetEvent(false);

        var first = true;
        while (!ct.IsCancellationRequested)
        {
            // Arm before reading, so a write that lands while we work is not missed.
            changed.Reset();
            var status = RegNotifyChangeKeyValue(key.Handle, false, RegNotifyChangeLastSet, changed.SafeWaitHandle, true);
            if (status != 0) throw new InvalidOperationException($"RegNotifyChangeKeyValue failed: {status}");

            // The first pass only arms the watch: a value already there is from before we started.
            if (first) _lastSeen = SafeRead();
            else await RelayAsync(ct).ConfigureAwait(false);
            first = false;

            await Task.Run(() => WaitHandle.WaitAny([changed, ct.WaitHandle]), CancellationToken.None).ConfigureAwait(false);
        }
    }

    /// <summary>One pass over whatever command is waiting.</summary>
    internal async Task<RelayOutcome> RelayAsync(CancellationToken ct)
    {
        string? raw;
        try { raw = ReadCommand(); }
        catch (Exception ex)
        {
            _logger.LogDebug(ex, "Could not read Steam's pending command.");
            return RelayOutcome.NothingToRelay;
        }

        var isNew = !string.Equals(raw, _lastSeen, StringComparison.Ordinal);
        _lastSeen = raw;
        if (string.IsNullOrWhiteSpace(raw)) return RelayOutcome.NothingToRelay;   // we cleared it ourselves, or Steam did
        if (!StrandedSteamCommand.TryParse(raw, out var exePath, out var tail))
        {
            _logger.LogDebug("Steam's pending command is not a steam.exe line with arguments, so it was left alone.");
            return RelayOutcome.NotACommand;
        }

        var steams = Processes().ToList();
        var now = DateTime.UtcNow;

        // The same line as last time is old unless a plain steam.exe has just run to write it again.
        if (!isNew && !steams.Any(s => s.HasHook == false && now - s.StartedUtc < Settle))
        {
            _logger.LogDebug("Steam's pending command has not changed and no plain steam.exe has just run, so it was left alone.");
            return RelayOutcome.Unchanged;
        }

        // A plain Steam that has been up for a while is a master with its own account's commands.
        if (steams.Any(s => s.HasHook == false && now - s.StartedUtc >= Settle))
        {
            _logger.LogDebug("A plain Steam is running and takes its own commands, so the relay leaves this one.");
            return RelayOutcome.LeftToPlainSteam;
        }

        // The steam.exe that wrote the line is usually still there for a moment: it names the account.
        // If it has already gone, the only isolated Steam that is running is the one that must have been meant.
        var askers = steams.Where(s => s.HasHook == false).Select(s => s.SessionId).Distinct().ToList();
        var candidates = askers.Count > 0
            ? askers
            : steams.Where(s => s.HasHook == true).Select(s => s.SessionId).Distinct().ToList();
        if (candidates.Count != 1)
        {
            _logger.LogWarning(
                "A plain steam.exe left the command '{Command}' where an isolated Steam cannot see it, but the relay " +
                "cannot tell which account it came from ({Count} candidate sessions). Nothing was relayed.",
                tail, candidates.Count);
            return RelayOutcome.Unattributed;
        }

        var session = candidates[0];
        var isolated = steams.FirstOrDefault(s => s.HasHook == true && s.SessionId == session);
        if (isolated is null)
        {
            // A forward with no isolated Steam would start a client without isolation (docs/steam-isolation.md).
            _logger.LogWarning(
                "A plain steam.exe in session {Session} left the command '{Command}', and that account has no isolated Steam " +
                "to hand it to. Nothing was relayed. Start Steam from its Start menu shortcut, which goes through the shim.",
                session, tail);
            return RelayOutcome.NoIsolatedSteam;
        }

        var launcher = _options.SteamIsolationLauncherPath;
        if (!FileExists(launcher))
        {
            _logger.LogWarning("The Steam isolation launcher is missing ({Launcher}), so a stranded Steam command was not relayed.", launcher);
            return RelayOutcome.Failed;
        }

        var steamExe = isolated.Path ?? exePath;
        var arguments = $"--steam \"{steamExe}\" --forward -- {tail}";
        try
        {
            var code = await RunInSession((uint)session, launcher, arguments, ct).ConfigureAwait(false);
            if (code != 0)
            {
                _logger.LogWarning("Handing the Steam command '{Command}' to the isolated Steam in session {Session} failed (launcher exit {Code}).",
                    tail, session, code);
                return RelayOutcome.Failed;
            }
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Handing the Steam command '{Command}' to the isolated Steam in session {Session} failed.", tail, session);
            return RelayOutcome.Failed;
        }

        try { ClearCommand(); _lastSeen = string.Empty; }
        catch (Exception ex) { _logger.LogDebug(ex, "Could not clear Steam's pending command after relaying it."); }

        _logger.LogInformation(
            "A plain steam.exe could not reach the isolated Steam, so its command '{Command}' was handed over in session {Session} (issue #150).",
            tail, session);
        return RelayOutcome.Relayed;
    }

    /// <summary>Tests: what the first pass of the watch recorded as already there.</summary>
    internal void SeenAtStart(string? value) => _lastSeen = value;

    private string? SafeRead()
    {
        try { return ReadCommand(); }
        catch { return null; }
    }

    private static RegistryKey? OpenSteamKey()
    {
        using var hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry32);
        return hklm.OpenSubKey(SteamKey, writable: false);
    }

    private static string? ReadCommandFromRegistry()
    {
        using var hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry32);
        using var key = hklm.OpenSubKey(SteamKey, writable: false);
        return key?.GetValue(CommandValue) as string;
    }

    private static void ClearCommandInRegistry()
    {
        using var hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry32);
        using var key = hklm.OpenSubKey(SteamKey, writable: true);
        key?.SetValue(CommandValue, string.Empty);
    }
}
