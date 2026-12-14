using Microsoft.Extensions.Logging;
using Microsoft.Extensions.Options;
using MultiSeat.Service.Configuration;
using MultiSeat.Service.SteamShim;
using Xunit;

namespace MultiSeat.Tests.SteamShim;

public sealed class StrandedSteamCommandTests
{
    [Fact]
    public void AQuotedSteamLineIsSplitIntoProgramAndArguments()
    {
        Assert.True(StrandedSteamCommand.TryParse(
            "\"C:\\Program Files (x86)\\Steam\\steam.exe\" -silent steam://rungameid/35140", out var exe, out var tail));
        Assert.Equal(@"C:\Program Files (x86)\Steam\steam.exe", exe);
        Assert.Equal("-silent steam://rungameid/35140", tail);
    }

    [Fact]
    public void AnUnquotedLineWorksAndTheProgramNameIsMatchedWithoutRegardToCase()
    {
        Assert.True(StrandedSteamCommand.TryParse(@"c:\steam\STEAM.EXE steam://open/friends", out var exe, out var tail));
        Assert.Equal(@"c:\steam\STEAM.EXE", exe);
        Assert.Equal("steam://open/friends", tail);
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("   ")]
    [InlineData("\"C:\\Steam\\steam.exe\"")]                               // no arguments: nothing to hand over
    [InlineData("\"C:\\Windows\\System32\\cmd.exe\" /c calc")]            // not Steam
    [InlineData("\"C:\\Steam\\steam.exe.evil\" -silent x")]               // only steam.exe itself
    [InlineData("\"C:\\Steam\\steam.exe -silent x")]                       // unterminated quote
    [InlineData("\"C:\\Steam\\steam.exe\" -silent \u0001x")]              // control character
    public void ALineThatIsNotASteamCommandIsRefused(string? raw)
    {
        Assert.False(StrandedSteamCommand.TryParse(raw, out _, out _));
    }

    [Fact]
    public void AnOverlongTailIsRefused()
    {
        var raw = "\"C:\\Steam\\steam.exe\" " + new string('a', StrandedSteamCommand.MaxTailLength + 1);
        Assert.False(StrandedSteamCommand.TryParse(raw, out _, out _));
        raw = "\"C:\\Steam\\steam.exe\" " + new string('a', StrandedSteamCommand.MaxTailLength);
        Assert.True(StrandedSteamCommand.TryParse(raw, out _, out _));
    }
}

public sealed class SteamStrandedLaunchRelayTests
{
    private const string Command = "\"C:\\Program Files (x86)\\Steam\\steam.exe\" -silent steam://rungameid/35140";
    private const string SteamPath = @"C:\Program Files (x86)\Steam\steam.exe";
    private const string Launcher = @"C:\Program Files\MultiSeat\SteamIsolation\MultiSeat.SteamLauncher.exe";

    private readonly CapturingRelayLogger _log = new();
    private readonly List<(uint Session, string Exe, string Args)> _runs = [];
    private string? _pending = Command;
    private bool _cleared;
    private int _exitCode;
    private bool _launcherExists = true;
    private Exception? _runnerThrows;

    private SteamStrandedLaunchRelay Relay(params SteamProcessInfo[] processes) =>
        new(_log, Options.Create(new MultiSeatOptions { SteamIsolationEnabled = true }),
            (session, exe, args, _) =>
            {
                _runs.Add((session, exe, args));
                if (_runnerThrows is not null) throw _runnerThrows;
                return Task.FromResult(_exitCode);
            })
        {
            Processes = () => processes,
            ReadCommand = () => _pending,
            ClearCommand = () => { _cleared = true; _pending = string.Empty; },
            FileExists = path => _launcherExists && path == Launcher,
        };

    private static SteamProcessInfo Isolated(int pid, int session) =>
        new(pid, session, SteamPath, DateTime.UtcNow.AddMinutes(-30), true);

    private static SteamProcessInfo Stub(int pid, int session, int ageSeconds = 1) =>
        new(pid, session, SteamPath, DateTime.UtcNow.AddSeconds(-ageSeconds), false);

    [Fact]
    public async Task TheCommandGoesToTheIsolatedSteamInTheSessionOfThePlainOneThatWroteIt()
    {
        var relay = Relay(Isolated(10, 1), Isolated(20, 5), Stub(30, 5));

        Assert.Equal(RelayOutcome.Relayed, await relay.RelayAsync(CancellationToken.None));

        var run = Assert.Single(_runs);
        Assert.Equal(5u, run.Session);
        Assert.Equal(Launcher, run.Exe);
        Assert.Equal($"--steam \"{SteamPath}\" --forward -- -silent steam://rungameid/35140", run.Args);
        Assert.True(_cleared);
        Assert.Contains(_log.Entries, e => e.Level == LogLevel.Information && e.Message.Contains("rungameid/35140"));
    }

    [Fact]
    public async Task WithThePlainProcessAlreadyGoneTheOnlyIsolatedSteamIsTheOneMeant()
    {
        var relay = Relay(Isolated(10, 1));

        Assert.Equal(RelayOutcome.Relayed, await relay.RelayAsync(CancellationToken.None));
        Assert.Equal(1u, Assert.Single(_runs).Session);
        Assert.True(_cleared);
    }

    [Fact]
    public async Task WithSeveralIsolatedSteamsAndNoPlainOneToNameTheAccountNothingIsRelayed()
    {
        // Guessing would start a game in someone else's account.
        var relay = Relay(Isolated(10, 1), Isolated(20, 5));

        Assert.Equal(RelayOutcome.Unattributed, await relay.RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
        Assert.False(_cleared);
        Assert.Contains(_log.Entries, e => e.Level == LogLevel.Warning);
    }

    [Fact]
    public async Task PlainProcessesInTwoSessionsAreAmbiguousToo()
    {
        var relay = Relay(Isolated(10, 1), Isolated(20, 5), Stub(30, 1), Stub(31, 5));

        Assert.Equal(RelayOutcome.Unattributed, await relay.RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
    }

    [Fact]
    public async Task AnAccountWithNoIsolatedSteamIsNotGivenOne()
    {
        // A forward with nothing to forward to would start a client without isolation.
        var relay = Relay(Isolated(10, 1), Stub(30, 5));

        Assert.Equal(RelayOutcome.NoIsolatedSteam, await relay.RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
        Assert.False(_cleared);
    }

    [Fact]
    public async Task APlainSteamThatHasBeenUpForAWhileKeepsItsOwnCommands()
    {
        var relay = Relay(Isolated(10, 1), new SteamProcessInfo(40, 1, SteamPath, DateTime.UtcNow.AddMinutes(-5), false));

        Assert.Equal(RelayOutcome.LeftToPlainSteam, await relay.RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
        Assert.False(_cleared);
    }

    [Fact]
    public async Task ASteamThatCannotBeReadIsNeitherAnAskerNorACandidate()
    {
        var unknown = new SteamProcessInfo(50, 9, SteamPath, DateTime.UtcNow.AddSeconds(-1), null);
        var relay = Relay(Isolated(10, 1), unknown);

        Assert.Equal(RelayOutcome.Relayed, await relay.RelayAsync(CancellationToken.None));
        Assert.Equal(1u, Assert.Single(_runs).Session);
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    public async Task NoCommandMeansNothingIsRun(string? pending)
    {
        _pending = pending;

        Assert.Equal(RelayOutcome.NothingToRelay, await Relay(Isolated(10, 1)).RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
    }

    [Fact]
    public async Task ALineThatIsNotASteamCommandIsLeftWhereItIs()
    {
        _pending = "\"C:\\Windows\\System32\\cmd.exe\" /c calc";

        Assert.Equal(RelayOutcome.NotACommand, await Relay(Isolated(10, 1)).RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
        Assert.False(_cleared);
    }

    [Fact]
    public async Task AMissingLauncherIsReportedAndTheCommandKept()
    {
        _launcherExists = false;

        Assert.Equal(RelayOutcome.Failed, await Relay(Isolated(10, 1)).RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
        Assert.False(_cleared);
        Assert.Contains(_log.Entries, e => e.Level == LogLevel.Warning && e.Message.Contains("missing"));
    }

    [Fact]
    public async Task ALauncherThatFailsLeavesTheCommandInPlace()
    {
        _exitCode = 3;

        Assert.Equal(RelayOutcome.Failed, await Relay(Isolated(10, 1)).RelayAsync(CancellationToken.None));
        Assert.Single(_runs);
        Assert.False(_cleared);
        Assert.Contains(_log.Entries, e => e.Level == LogLevel.Warning && e.Message.Contains("exit 3"));
    }

    [Fact]
    public async Task ALauncherThatCannotBeStartedInTheSessionIsReportedNotThrown()
    {
        _runnerThrows = new InvalidOperationException("no token");

        Assert.Equal(RelayOutcome.Failed, await Relay(Isolated(10, 1)).RelayAsync(CancellationToken.None));
        Assert.False(_cleared);
    }

    [Fact]
    public async Task ALineThatWasDeclinedIsNotRunLaterOnAnUnrelatedWrite()
    {
        // Two isolated Steams and no plain one to name the account: declined, and the line stays in the key.
        var relay = Relay(Isolated(10, 1), Isolated(20, 5));
        Assert.Equal(RelayOutcome.Unattributed, await relay.RelayAsync(CancellationToken.None));

        // Something else in Steam's key changes and wakes the watch. The old line must not be acted on,
        // even once an account could be named.
        relay.Processes = () => [Isolated(10, 1)];
        Assert.Equal(RelayOutcome.Unchanged, await relay.RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
        Assert.False(_cleared);
    }

    [Fact]
    public async Task TheSameLineWrittenAgainIsActedOnWhenAPlainSteamHasJustRun()
    {
        var relay = Relay(Isolated(10, 1), Isolated(20, 5));
        Assert.Equal(RelayOutcome.Unattributed, await relay.RelayAsync(CancellationToken.None));

        // The same game launched again: a plain steam.exe is alive in session 5 and writes the same text.
        relay.Processes = () => [Isolated(10, 1), Isolated(20, 5), Stub(30, 5)];
        Assert.Equal(RelayOutcome.Relayed, await relay.RelayAsync(CancellationToken.None));
        Assert.Equal(5u, Assert.Single(_runs).Session);
    }

    [Fact]
    public async Task ALineAlreadyThereWhenTheWatchBeganIsNotRunOnTheFirstUnrelatedWrite()
    {
        var relay = Relay(Isolated(10, 1));

        // No plain steam.exe has run and the value is the one the watch saw when it began.
        relay.SeenAtStart(Command);
        Assert.Equal(RelayOutcome.Unchanged, await relay.RelayAsync(CancellationToken.None));
        Assert.Empty(_runs);
    }

    [Fact]
    public async Task ANewLineAfterOneWasRelayedAndClearedIsRunAgain()
    {
        var relay = Relay(Isolated(10, 1));
        Assert.Equal(RelayOutcome.Relayed, await relay.RelayAsync(CancellationToken.None));

        _pending = Command;   // the same text written again after our clearing
        Assert.Equal(RelayOutcome.Relayed, await relay.RelayAsync(CancellationToken.None));
        Assert.Equal(2, _runs.Count);
    }
}

/// <summary>The real change notification, on a key of the test's own under HKCU. Steam's key is never touched.</summary>
public sealed class SteamStrandedLaunchRelayWatchTests : IDisposable
{
    private const string Command = "\"C:\\Steam\\steam.exe\" -silent steam://rungameid/1";
    private readonly string _path = @"Software\MultiSeatTests\relay-" + Guid.NewGuid().ToString("N");
    private readonly Microsoft.Win32.RegistryKey _key;

    public SteamStrandedLaunchRelayWatchTests()
    {
        _key = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(_path, writable: true);
    }

    public void Dispose()
    {
        _key.Dispose();
        Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(_path, throwOnMissingSubKey: false);
    }

    private SteamStrandedLaunchRelay Relay(List<string> runs) =>
        new(new CapturingRelayLogger(),
            Options.Create(new MultiSeatOptions { SteamIsolationEnabled = true }),
            (session, exe, args, _) => { lock (runs) runs.Add(args); return Task.FromResult(0); })
        {
            OpenWatchedKey = () => Microsoft.Win32.Registry.CurrentUser.OpenSubKey(_path, writable: false),
            ReadCommand = () => _key.GetValue("TempAppCmdLine") as string,
            ClearCommand = () => _key.SetValue("TempAppCmdLine", string.Empty),
            Processes = () => [new SteamProcessInfo(10, 1, @"C:\Steam\steam.exe", DateTime.UtcNow.AddMinutes(-9), true)],
            FileExists = _ => true,
        };

    private static async Task<bool> WaitFor(Func<bool> condition)
    {
        for (var i = 0; i < 100 && !condition(); i++) await Task.Delay(50);
        return condition();
    }

    [Fact]
    public async Task AValueWrittenAfterTheWatchStartedIsRelayedOnceAndClearedAndAnOldOneIsIgnored()
    {
        _key.SetValue("TempAppCmdLine", "\"C:\\Steam\\steam.exe\" -silent steam://rungameid/OLD");   // left from before
        var runs = new List<string>();
        using var relay = Relay(runs);
        await relay.StartAsync(CancellationToken.None);
        try
        {
            await Task.Delay(500);
            lock (runs) Assert.Empty(runs);   // the old value is not acted on

            _key.SetValue("TempAppCmdLine", Command);

            Assert.True(await WaitFor(() => { lock (runs) return runs.Count == 1; }));
            Assert.Contains("steam://rungameid/1", runs[0]);
            Assert.True(await WaitFor(() => string.IsNullOrEmpty(_key.GetValue("TempAppCmdLine") as string)));

            await Task.Delay(500);   // our own clearing wakes the watch; an empty value must not run anything
            lock (runs) Assert.Single(runs);

            _key.SetValue("TempAppCmdLine", Command);   // the same line again is a new launch
            Assert.True(await WaitFor(() => { lock (runs) return runs.Count == 2; }));

            // A line that is declined stays in the key. Steam writes many other values there, and one of those
            // must not make the relay run the old line. Two isolated Steams and no plain one: nobody to name.
            relay.Processes = () =>
            [
                new SteamProcessInfo(10, 1, @"C:\Steam\steam.exe", DateTime.UtcNow.AddMinutes(-9), true),
                new SteamProcessInfo(11, 5, @"C:\Steam\steam.exe", DateTime.UtcNow.AddMinutes(-9), true),
            ];
            _key.SetValue("TempAppCmdLine", Command);   // declined: the account is ambiguous
            await Task.Delay(500);
            lock (runs) Assert.Equal(2, runs.Count);
            relay.Processes = () => [new SteamProcessInfo(10, 1, @"C:\Steam\steam.exe", DateTime.UtcNow.AddMinutes(-9), true)];
            _key.SetValue("ActiveUser", 12345);          // an unrelated write wakes the watch
            await Task.Delay(700);
            lock (runs) Assert.Equal(2, runs.Count);
            Assert.Equal(Command, _key.GetValue("TempAppCmdLine") as string);   // still there, untouched
        }
        finally
        {
            await relay.StopAsync(CancellationToken.None);
        }
    }
}

internal sealed class CapturingRelayLogger : ILogger<SteamStrandedLaunchRelay>
{
    public List<(LogLevel Level, string Message)> Entries { get; } = [];
    public IDisposable? BeginScope<TState>(TState state) where TState : notnull => null;
    public bool IsEnabled(LogLevel logLevel) => true;
    public void Log<TState>(LogLevel logLevel, EventId eventId, TState state, Exception? exception,
        Func<TState, Exception?, string> formatter) => Entries.Add((logLevel, formatter(state, exception)));
}
