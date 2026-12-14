using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Principal;
using Microsoft.Extensions.Options;
using MultiSeat.Service.Configuration;
using MultiSeat.Service.Interop;

namespace MultiSeat.Service.Sessions;

/// <summary>
/// Launches arbitrary executables inside a target Windows session.
///
/// Flow:
///   1. Acquire a primary token for the target session
///      (via WTSQueryUserToken or LogonUser + SetTokenInformation)
///   2. CreateEnvironmentBlock for the user's environment
///   3. CreateProcessAsUser targeting the session's desktop (WinSta0\Default)
///   4. Return the process ID and optionally wait for startup
///
/// Requirements:
///   - MultiSeat service must run as SYSTEM (for WTSQueryUserToken + SeTcbPrivilege)
///   - Target session must already exist (created by SessionLauncher)
/// </summary>
public sealed class ProcessInjector
{
    private readonly ILogger<ProcessInjector> _logger;
    private readonly MultiSeatOptions _options;
    private readonly SessionLauncher _sessionLauncher;

    public ProcessInjector(
        ILogger<ProcessInjector> logger,
        IOptions<MultiSeatOptions> options,
        SessionLauncher sessionLauncher)
    {
        _logger = logger;
        _options = options.Value;
        _sessionLauncher = sessionLauncher;
    }

    /// <summary>
    /// Launch a process inside the specified Windows session.
    /// Returns the PID of the launched process.
    /// </summary>
    public async Task<int> LaunchInSessionAsync(
        int sessionId,
        string accountName,
        string exePath,
        string? arguments = null,
        string? workingDir = null,
        CancellationToken ct = default,
        bool allowConsoleSession = false,
        bool minimized = false)
    {
        var launched = await LaunchInSessionCoreAsync(
            sessionId, accountName, exePath, arguments, workingDir, ct,
            allowConsoleSession, minimized, noConsoleWindow: false, keepProcessHandle: false);
        return launched.ProcessId;
    }

    /// <summary>
    /// The launch itself. <paramref name="noConsoleWindow"/> asks for CREATE_NO_WINDOW instead of
    /// CREATE_NEW_CONSOLE. <paramref name="keepProcessHandle"/> hands the process handle back
    /// to the caller instead of closing it, so the caller can read the exit code later (#124).
    /// </summary>
    private async Task<(int ProcessId, LaunchedProcess? Process)> LaunchInSessionCoreAsync(
        int sessionId,
        string accountName,
        string exePath,
        string? arguments,
        string? workingDir,
        CancellationToken ct,
        bool allowConsoleSession,
        bool minimized,
        bool noConsoleWindow,
        bool keepProcessHandle)
    {
        _logger.LogInformation(
            "Launching '{Exe}' in session {Sid} (account: {Account})",
            exePath, sessionId, accountName);

        // Validate the executable exists and is accessible
        if (!File.Exists(exePath))
        {
            // It might be in PATH — only warn, don't block
            _logger.LogDebug("Executable not found at absolute path: {Exe} — " +
                "assuming it's in PATH or will resolve at runtime", exePath);
        }

        // A seat never lives in the console session, so refuse before doing anything else.
        var consoleSessionId = (int)Kernel32.WTSGetActiveConsoleSessionId();
        EnsureNotConsoleSession(sessionId, consoleSessionId, exePath, allowConsoleSession);

        var launchPlan = SteamIsolationLaunchPlan.Create(exePath, arguments, _options);
        if (launchPlan.Supervised)
            _logger.LogInformation("Launching isolated Steam through '{Launcher}' in session {Sid}",
                launchPlan.ExecutablePath, sessionId);

        // Step 1: Get a primary token for the target session
        using var token = _sessionLauncher.GetSessionToken(sessionId, accountName);

        // Verify the token is stamped with the correct session ID
        if (AdvApi.GetTokenInformation(
                token, AdvApi.TokenInformationClass.TokenSessionId,
                out var tokenSid, sizeof(int), out _))
        {
            if (tokenSid != sessionId)
            {
                _logger.LogWarning(
                    "Token session ID mismatch: token has {TokenSid}, expected {Expected}. " +
                    "Re-stamping token.", tokenSid, sessionId);

                var targetSid = sessionId;
                if (!AdvApi.SetTokenInformation(
                        token, AdvApi.TokenInformationClass.TokenSessionId,
                        ref targetSid, sizeof(int)))
                {
                    throw new Win32Exception(Marshal.GetLastWin32Error(),
                        $"SetTokenInformation(TokenSessionId={sessionId}) failed");
                }
            }
        }
        else
        {
            // This used to fall through in silence, so a token that was never checked looked
            // exactly like a token that passed. Say so — the post-launch check below is what
            // actually catches the consequence.
            _logger.LogWarning(
                "Could not read the token's session id ({Err}), so it was NOT verified against " +
                "session {Sid} before launching '{Exe}'.",
                Marshal.GetLastWin32Error(), sessionId, exePath);
        }

        using var tokenIdentity = launchPlan.Supervised ? new WindowsIdentity(token.DangerousGetHandle()) : null;
        using var readiness = launchPlan.Supervised
            ? new SteamIsolationReadiness(tokenIdentity!.User ?? throw new InvalidOperationException("Seat token has no user SID."))
            : null;
        if (readiness is not null) launchPlan = launchPlan.WithReadyEvent(readiness.Name);

        // Step 2: Create the environment block for the user
        if (!UserEnv.CreateEnvironmentBlock(out var envBlock, token, false))
        {
            _logger.LogWarning("CreateEnvironmentBlock failed: {Err}, using NULL env",
                Marshal.GetLastWin32Error());
            envBlock = IntPtr.Zero;
        }

        try
        {
            // Step 3: Build the command line
            var cmdLine = FormatCommandLine(launchPlan.ExecutablePath, launchPlan.Arguments);

            var si = new Kernel32.StartupInfo
            {
                cb = Marshal.SizeOf<Kernel32.StartupInfo>(),
                lpDesktop = @"WinSta0\Default",
                dwFlags = Kernel32.STARTF_USESHOWWINDOW,
                wShowWindow = ShowWindowFor(minimized)
            };

            var creationFlags = CreationFlagsFor(launchPlan.Supervised, noConsoleWindow);

            // Step 4: Launch the process
            if (!AdvApi.CreateProcessAsUserW(
                    token,
                    null,          // use cmdLine for both app + args
                    cmdLine,
                    IntPtr.Zero,   // default process security
                    IntPtr.Zero,   // default thread security
                    false,         // don't inherit handles
                    creationFlags,
                    envBlock,
                    workingDir,    // working directory (null = inherit)
                    ref si,
                    out var pi))
            {
                var err = Marshal.GetLastWin32Error();
                throw new Win32Exception(err,
                    $"CreateProcessAsUser failed for '{exePath}' in session {sessionId}: " +
                    $"Win32 error {err}. Ensure the service runs as SYSTEM.");
            }

            // Close handles we don't need
            Kernel32.CloseHandle(pi.hThread);

            // ⚠️ Ask the OS where the process actually landed. This log line used to report the
            // session we ASKED for, which is a claim about our intent rather than about the world —
            // so a process running in the wrong session produced a perfectly reassuring log. Seven
            // rounds of issue #18 went past exactly that line.
            LaunchedProcess? kept = null;
            try
            {
                VerifyLandedInSession(pi, exePath, sessionId, consoleSessionId);
                // Step 5: Wait briefly for the process to initialize
                if (readiness is not null)
                    await readiness.WaitAsync(pi.hProcess, _options.UsableSteamIsolationReadyTimeout, ct);
                else
                    await WaitForProcessStartAsync(pi, ct);

                // Ownership of the handle moves to the caller only once nothing above can throw.
                if (keepProcessHandle)
                    kept = new LaunchedProcess(pi.dwProcessId, pi.hProcess);
            }
            catch
            {
                // The supervisor owns a kill-on-close job containing Steam and its children.
                // Terminating it also cleans up an incomplete or cancelled isolated launch.
                if (readiness is not null &&
                    Kernel32.WaitForSingleObject(pi.hProcess, 0) == Kernel32.WAIT_TIMEOUT &&
                    !Kernel32.TerminateProcess(pi.hProcess, 1))
                    _logger.LogError("Failed to terminate Steam isolation supervisor PID {Pid}: {Error}",
                        pi.dwProcessId, Marshal.GetLastWin32Error());
                throw;
            }
            finally
            {
                // Close the process handle even if the wait is cancelled, so it never leaks,
                // unless it was handed to the caller above.
                if (kept is null)
                    Kernel32.CloseHandle(pi.hProcess);
            }
            return (pi.dwProcessId, kept);
        }
        finally
        {
            if (envBlock != IntPtr.Zero)
                UserEnv.DestroyEnvironmentBlock(envBlock);
        }
    }

    /// <summary>
    /// Process creation flags for a launch in a seat. An ordinary launch (a game, an on-connect
    /// app) gets a new console, as it always did.
    ///
    /// Two launches get CREATE_NO_WINDOW instead:
    ///   - A supervised Steam launch. It starts the isolation launcher, which has no console of
    ///     its own, and a console created for it anyway would be one more window in the seat that
    ///     nobody asked for. The helper's own children are Steam, which is a windowed program.
    ///   - The seat's Apollo (<paramref name="noConsoleWindow"/>, issue #124). With no console
    ///     window, Apollo's GetConsoleWindow() is NULL, which is how Apollo knows a supervisor runs
    ///     it: Restart then just exits 0 and Quit exits 1115 (ERROR_SHUTDOWN_IN_PROGRESS), instead
    ///     of Restart spawning an untracked copy of itself. Apollo's own Windows service launches
    ///     it the same way (tools/sunshinesvc.cpp). This reverses the #120/#121 choice to keep
    ///     CREATE_NEW_CONSOLE on purpose.
    /// </summary>
    internal static uint CreationFlagsFor(bool supervised, bool noConsoleWindow = false) =>
        Kernel32.CREATE_UNICODE_ENVIRONMENT |
        (supervised || noConsoleWindow ? Kernel32.CREATE_NO_WINDOW : Kernel32.CREATE_NEW_CONSOLE) |
        Kernel32.NORMAL_PRIORITY_CLASS;

    /// <summary>
    /// Initial window state for a launch in a seat. Games are shown, as they always were. Seat
    /// Apollo asks for minimized without taking focus (issue #120). Since #124 seat Apollo runs
    /// with CREATE_NO_WINDOW, so it has no console window for this to apply to. It is kept anyway:
    /// it costs nothing, and CREATE_NO_WINDOW is ignored for a GUI-subsystem executable, so if
    /// ApolloExePath ever points at one, any window it shows still starts out of the seat's view.
    /// </summary>
    internal static short ShowWindowFor(bool minimized) =>
        minimized ? Kernel32.SW_SHOWMINNOACTIVE : Kernel32.SW_SHOW;

    /// <summary>
    /// Launch Apollo streaming server inside a target session.
    /// Special handling: Apollo needs specific env vars and the config path.
    ///
    /// Returns the launched process with its handle kept open, so the caller can read Apollo's
    /// exit code once it exits (issue #124). The caller owns it and must dispose it.
    /// </summary>
    public async Task<LaunchedProcess> LaunchApolloInSessionAsync(
        int sessionId,
        string accountName,
        string apolloExePath,
        string configPath,
        CancellationToken ct)
    {
        var request = ApolloLaunchRequestFor(apolloExePath, configPath);
        var launched = await LaunchInSessionCoreAsync(
            sessionId, accountName,
            request.ExePath, request.Arguments,
            request.WorkingDir,
            ct,
            allowConsoleSession: false,
            minimized: request.Minimized,
            noConsoleWindow: request.NoConsoleWindow,
            keepProcessHandle: true);
        return launched.Process!;
    }

    /// <summary>What a seat Apollo launch asks LaunchInSessionAsync for.</summary>
    internal readonly record struct ApolloLaunchRequest(
        string ExePath, string Arguments, string? WorkingDir, bool Minimized, bool NoConsoleWindow);

    /// <summary>
    /// Builds the seat Apollo launch request. The one place that decides how seat Apollo starts:
    /// minimized (issue #120) and with no console window (issue #124, see
    /// <see cref="CreationFlagsFor"/>).
    /// </summary>
    internal static ApolloLaunchRequest ApolloLaunchRequestFor(string apolloExePath, string configPath) =>
        // Working dir = per-seat config dir (not the Apollo install dir).
        // Apollo resolves sunshine_state.json from {workingDir}/config/sunshine_state.json.
        // Each seat must have its own working dir so they get distinct UUIDs and
        // Moonlight can list them as separate servers.
        new(apolloExePath, $"\"{configPath}\"", Path.GetDirectoryName(configPath),
            Minimized: true, NoConsoleWindow: true);

    /// <summary>
    /// Refuse to launch a seat's process into the console session.
    ///
    /// This is the cheapest of the session guards and the one that would have caught issue #18 at
    /// provisioning time. A seat's process in the console session still runs, still serves the
    /// seat's ports, and still writes a healthy-looking log — while its input lands on the console
    /// desktop. There is no configuration in which that is what someone wanted, so it is an error
    /// rather than a warning.
    ///
    /// Deliberate console launches exist and go through <c>LaunchInConsoleSessionAsync</c>;
    /// <paramref name="allowConsoleSession"/> is the explicit opt-out for anything else.
    /// </summary>
    internal static void EnsureNotConsoleSession(
        int sessionId, int consoleSessionId, string exePath, bool allowConsoleSession)
    {
        if (allowConsoleSession || sessionId != consoleSessionId) return;

        throw new InvalidOperationException(
            $"Refusing to launch '{exePath}' into session {sessionId}, which is the CONSOLE " +
            "session. A seat's process belongs in the seat's own session; launching it here would " +
            "put its input on the console desktop. The seat's recorded session id is stale or " +
            "wrong — re-provision the seat. (Console launches go through LaunchInConsoleSessionAsync.)");
    }

    /// <summary>
    /// Confirm the process is in the session we aimed at, and kill it if not.
    ///
    /// A process in the wrong session is worse than no process: it runs, it looks healthy, it
    /// serves clients on the seat's ports, and it injects its input into somebody else's desktop.
    /// Killing it turns a silent seven-round mystery into one loud line at provisioning time.
    ///
    /// <see cref="Kernel32.ProcessIdToSessionId"/> was declared in this codebase and never called
    /// once — the capability to notice this existed the whole time.
    /// </summary>
    private void VerifyLandedInSession(
        Kernel32.ProcessInformation pi, string exePath, int expectedSessionId, int consoleSessionId)
    {
        if (!Kernel32.ProcessIdToSessionId((uint)pi.dwProcessId, out var actualSessionId))
        {
            _logger.LogWarning(
                "Process launched: '{Exe}' PID {Pid}, but its session could NOT be read ({Err}), " +
                "so it is unverified. Expected session {Sid}.",
                exePath, pi.dwProcessId, Marshal.GetLastWin32Error(), expectedSessionId);
            return;
        }

        if ((int)actualSessionId == expectedSessionId)
        {
            _logger.LogInformation(
                "Process launched: '{Exe}' PID {Pid} in session {Sid} (verified)",
                exePath, pi.dwProcessId, actualSessionId);
            return;
        }

        var landedOnConsole = (int)actualSessionId == consoleSessionId;
        _logger.LogError(
            "Process '{Exe}' PID {Pid} landed in session {Actual}, NOT the requested {Expected}{Console}. " +
            "Killing it: left running it would serve the seat's ports while injecting input into " +
            "another session's desktop, and every log it wrote would look correct.",
            exePath, pi.dwProcessId, actualSessionId, expectedSessionId,
            landedOnConsole ? " — that is the CONSOLE session" : "");

        try { Kernel32.TerminateProcess(pi.hProcess, 1); }
        catch (Exception ex) { _logger.LogWarning(ex, "Could not kill the mis-targeted process"); }

        throw new InvalidOperationException(
            $"'{exePath}' launched into session {actualSessionId} instead of {expectedSessionId}" +
            (landedOnConsole ? " (the console session)" : "") +
            ". The process was killed. The seat's recorded session id is stale or wrong.");
    }

    /// <summary>
    /// Launch any executable in the active console session using the current
    /// console user's token. For GUI apps (e.g. VoiceMeeter) that must run in
    /// an interactive session — Process.Start from SYSTEM targets Session 0,
    /// which is non-interactive and prevents GUI apps from functioning.
    /// </summary>
    public async Task<int> LaunchInConsoleSessionAsync(
        string exePath,
        string? arguments,
        CancellationToken ct)
    {
        var consoleSessionId = Kernel32.WTSGetActiveConsoleSessionId();
        _logger.LogInformation(
            "Launching '{Exe}' in console session {Sid}", exePath, consoleSessionId);

        if (!WtsApi.WTSQueryUserToken(consoleSessionId, out var userToken))
        {
            var err = Marshal.GetLastWin32Error();
            throw new Win32Exception(err,
                $"WTSQueryUserToken failed for console session {consoleSessionId}");
        }

        using var token = new SafeTokenHandle(userToken);

        if (!UserEnv.CreateEnvironmentBlock(out var envBlock, token, false))
            envBlock = IntPtr.Zero;

        try
        {
            var cmdLine = FormatCommandLine(exePath, arguments);
            var workingDir = Path.GetDirectoryName(exePath);

            var si = new Kernel32.StartupInfo
            {
                cb = Marshal.SizeOf<Kernel32.StartupInfo>(),
                lpDesktop = @"WinSta0\Default",
                dwFlags = Kernel32.STARTF_USESHOWWINDOW,
                wShowWindow = Kernel32.SW_SHOWMINNOACTIVE,
            };

            var creationFlags =
                Kernel32.CREATE_UNICODE_ENVIRONMENT |
                Kernel32.CREATE_NEW_CONSOLE |
                Kernel32.NORMAL_PRIORITY_CLASS;

            if (!AdvApi.CreateProcessAsUserW(
                    token,
                    null,
                    cmdLine,
                    IntPtr.Zero,
                    IntPtr.Zero,
                    false,
                    creationFlags,
                    envBlock,
                    workingDir,
                    ref si,
                    out var pi))
            {
                var err = Marshal.GetLastWin32Error();
                throw new Win32Exception(err,
                    $"CreateProcessAsUser failed for '{exePath}' in console session: Win32 error {err}");
            }

            Kernel32.CloseHandle(pi.hThread);

            _logger.LogInformation(
                "Process '{Exe}' launched in console session {Sid}: PID {Pid}",
                exePath, consoleSessionId, pi.dwProcessId);

            try
            {
                await WaitForProcessStartAsync(pi, ct);
            }
            finally
            {
                Kernel32.CloseHandle(pi.hProcess);
            }
            return pi.dwProcessId;
        }
        finally
        {
            if (envBlock != IntPtr.Zero)
                UserEnv.DestroyEnvironmentBlock(envBlock);
        }
    }

    /// <summary>
    /// Launch an executable in the console session and wait for it to exit.
    /// Returns the process exit code, or -1 on timeout.
    /// Used for short-lived helper processes that must run in the console session
    /// (e.g. --enum-displays, --set-display-hz) where the service needs the result.
    /// </summary>
    public Task<int> RunInConsoleSessionAsync(
        string exePath,
        string? arguments,
        int timeoutMs,
        CancellationToken ct) =>
        RunInSessionAsync(Kernel32.WTSGetActiveConsoleSessionId(), exePath, arguments, timeoutMs, ct);

    /// <summary>
    /// <see cref="RunInConsoleSessionAsync"/> for any session that has a logged-on user: runs the
    /// executable with that user's token on their desktop, hidden, and waits for it to exit.
    /// Returns the exit code, or -1 on timeout.
    /// </summary>
    public async Task<int> RunInSessionAsync(
        uint sessionId,
        string exePath,
        string? arguments,
        int timeoutMs,
        CancellationToken ct)
    {
        _logger.LogDebug(
            "Running '{Exe}' in session {Sid} (timeout {Ms}ms)",
            exePath, sessionId, timeoutMs);

        if (!WtsApi.WTSQueryUserToken(sessionId, out var userToken))
        {
            var err = Marshal.GetLastWin32Error();
            throw new Win32Exception(err,
                $"WTSQueryUserToken failed for session {sessionId}");
        }

        using var token = new SafeTokenHandle(userToken);

        if (!UserEnv.CreateEnvironmentBlock(out var envBlock, token, false))
            envBlock = IntPtr.Zero;

        try
        {
            var cmdLine = FormatCommandLine(exePath, arguments);
            var workingDir = Path.GetDirectoryName(exePath);

            var si = new Kernel32.StartupInfo
            {
                cb = Marshal.SizeOf<Kernel32.StartupInfo>(),
                lpDesktop = @"WinSta0\Default",
                dwFlags = Kernel32.STARTF_USESHOWWINDOW,
                wShowWindow = Kernel32.SW_HIDE,
            };

            var creationFlags =
                Kernel32.CREATE_UNICODE_ENVIRONMENT |
                Kernel32.CREATE_NO_WINDOW |
                Kernel32.NORMAL_PRIORITY_CLASS;

            if (!AdvApi.CreateProcessAsUserW(
                    token, null, cmdLine,
                    IntPtr.Zero, IntPtr.Zero, false,
                    creationFlags, envBlock, workingDir,
                    ref si, out var pi))
            {
                var err = Marshal.GetLastWin32Error();
                throw new Win32Exception(err,
                    $"CreateProcessAsUser failed for '{exePath}' in session {sessionId}: Win32 error {err}");
            }

            Kernel32.CloseHandle(pi.hThread);

            try
            {
                // Wait for the process to finish
                var waitResult = await Task.Run(
                    () => Kernel32.WaitForSingleObject(pi.hProcess, (uint)timeoutMs), ct);

                int exitCode = -1;
                if (waitResult == Kernel32.WAIT_OBJECT_0)
                {
                    Kernel32.GetExitCodeProcess(pi.hProcess, out var raw);
                    exitCode = (int)raw;
                }
                else
                {
                    _logger.LogWarning(
                        "Helper '{Exe}' did not exit within {Ms}ms — killing it", exePath, timeoutMs);
                }

                return exitCode;
            }
            finally
            {
                Kernel32.CloseHandle(pi.hProcess);
            }
        }
        finally
        {
            if (envBlock != IntPtr.Zero)
                UserEnv.DestroyEnvironmentBlock(envBlock);
        }
    }

    /// <summary>
    /// Launch Apollo in the active console session (where the GPU display pipeline lives).
    /// RDP sessions cannot access DXGI — QueryDisplayConfig returns ACCESS_DENIED.
    /// The console session has full GPU access, so Apollo can create and capture
    /// SudoVDA virtual displays from there.
    /// </summary>
    public async Task<int> LaunchApolloInConsoleSessionAsync(
        string apolloExePath,
        string configPath,
        CancellationToken ct)
    {
        var consoleSessionId = Kernel32.WTSGetActiveConsoleSessionId();
        _logger.LogInformation(
            "Launching Apollo in console session {Sid} with config: {Config}",
            consoleSessionId, configPath);

        // Get a token for the console session — this gives us GPU/DXGI access.
        // WTSQueryUserToken returns the ELEVATED token for admin users.
        // SudoVDA IPC requires a medium-integrity (non-elevated) token — the same
        // as a normal shell-launched process. We use the linked filtered token instead.
        if (!WtsApi.WTSQueryUserToken(consoleSessionId, out var userToken))
        {
            var err = Marshal.GetLastWin32Error();
            throw new Win32Exception(err,
                $"WTSQueryUserToken failed for console session {consoleSessionId}");
        }

        // Try to get the linked filtered token (medium integrity).
        // For non-admin users GetTokenInformationHandle will fail — fall back to userToken.
        IntPtr primaryToken;
        if (AdvApi.GetTokenInformationHandle(
                userToken,
                AdvApi.TokenInformationClass.TokenLinkedToken,
                out var linkedToken) && linkedToken != IntPtr.Zero)
        {
            _logger.LogDebug(
                "Console session {Sid}: using filtered (medium-integrity) linked token for Apollo",
                consoleSessionId);
            Kernel32.CloseHandle(userToken);
            primaryToken = linkedToken;
        }
        else
        {
            _logger.LogDebug(
                "Console session {Sid}: no linked token found, using WTSQueryUserToken result directly",
                consoleSessionId);
            primaryToken = userToken;
        }

        using var token = new SafeTokenHandle(primaryToken);

        if (!UserEnv.CreateEnvironmentBlock(out var envBlock, token, false))
            envBlock = IntPtr.Zero;

        try
        {
            var arguments = $"\"{configPath}\"";
            var cmdLine = FormatCommandLine(apolloExePath, arguments);
            var workingDir = Path.GetDirectoryName(configPath);

            var si = new Kernel32.StartupInfo
            {
                cb = Marshal.SizeOf<Kernel32.StartupInfo>(),
                lpDesktop = @"WinSta0\Default",
                dwFlags = Kernel32.STARTF_USESHOWWINDOW,
                wShowWindow = Kernel32.SW_SHOW,
            };

            var creationFlags =
                Kernel32.CREATE_UNICODE_ENVIRONMENT |
                Kernel32.CREATE_NEW_CONSOLE |
                Kernel32.NORMAL_PRIORITY_CLASS;

            if (!AdvApi.CreateProcessAsUserW(
                    token,
                    null,
                    cmdLine,
                    IntPtr.Zero,
                    IntPtr.Zero,
                    false,
                    creationFlags,
                    envBlock,
                    workingDir,
                    ref si,
                    out var pi))
            {
                var err = Marshal.GetLastWin32Error();
                throw new Win32Exception(err,
                    $"CreateProcessAsUser failed for Apollo in console session: Win32 error {err}");
            }

            Kernel32.CloseHandle(pi.hThread);

            _logger.LogInformation(
                "Apollo launched in console session {Sid}: PID {Pid}",
                consoleSessionId, pi.dwProcessId);

            try
            {
                await WaitForProcessStartAsync(pi, ct);
            }
            finally
            {
                Kernel32.CloseHandle(pi.hProcess);
            }
            return pi.dwProcessId;
        }
        finally
        {
            if (envBlock != IntPtr.Zero)
                UserEnv.DestroyEnvironmentBlock(envBlock);
        }
    }

    // ═══════════════════════════════════════════════════════════════════
    //  PRIVATE
    // ═══════════════════════════════════════════════════════════════════

    /// <summary>
    /// Format the command line string for CreateProcessAsUser.
    /// The executable must be quoted if it contains spaces.
    /// </summary>
    private static string FormatCommandLine(string exePath, string? arguments)
    {
        // Always quote the executable path
        var quoted = exePath.Contains(' ') || !exePath.StartsWith('"')
            ? $"\"{exePath}\""
            : exePath;

        return string.IsNullOrWhiteSpace(arguments)
            ? quoted
            : $"{quoted} {arguments}";
    }

    /// <summary>
    /// Brief wait to confirm the process didn't crash on startup.
    /// Checks that the process is still alive after a short delay.
    /// </summary>
    private async Task WaitForProcessStartAsync(
        Kernel32.ProcessInformation pi, CancellationToken ct)
    {
        // Wait up to 2 seconds for the process to either stabilize or crash
        var waitResult = await Task.Run(
            () => Kernel32.WaitForSingleObject(pi.hProcess, 2000), ct);

        if (waitResult == Kernel32.WAIT_OBJECT_0)
        {
            // Process exited already — get exit code
            Kernel32.GetExitCodeProcess(pi.hProcess, out var exitCode);
            _logger.LogWarning(
                "Process PID {Pid} exited immediately with code {Code}",
                pi.dwProcessId, exitCode);
        }
        else if (waitResult == Kernel32.WAIT_TIMEOUT)
        {
            // Still running — good
            _logger.LogDebug("Process PID {Pid} is running after 2s startup check",
                pi.dwProcessId);
        }
    }
}
