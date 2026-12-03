using System.Diagnostics;
using System.Text;
using System.Text.Json;
using Xunit;

namespace MultiSeat.Tests.Scripts;

/// <summary>
/// prerequisites\lib\vdd-lib.ps1 decides whether the OPTIONAL persistent virtual display driver
/// (MttVDD, VirtualDrivers/Virtual-Display-Driver) is installed. It is shared by
/// install-prerequisites.ps1 and install-service.ps1.
///
/// Measured on the reference host (2026-12-03): two MttVDD devices were installed alongside three other
/// virtual display drivers, and the two old checks were wrong in opposite directions.
///   - install-service.ps1 looked for a Windows service named VirtualDisplayDriver. There is none, so it
///     printed "MttVDD not installed" with MttVDD present.
///   - install-prerequisites.ps1 matched any device NAME containing "VDD", "Virtual Display" or "MTT", so
///     the Amyuni and Sunshine drivers would have made it say "Already installed" with MttVDD absent.
///
/// These run the real library in real PowerShell processes (Windows PowerShell 5.1, and 7 when present)
/// against FAKE device objects. Nothing reads the machine's devices, and none of it needs elevation.
/// </summary>
public class VddDetectionTests
{
    private static readonly string RepoRoot = FindRepoRoot();
    private static readonly string Lib = Path.Combine(RepoRoot, "prerequisites", "lib", "vdd-lib.ps1");
    private static readonly string Prereq = Path.Combine(RepoRoot, "prerequisites", "install-prerequisites.ps1");
    private static readonly string InstallService = Path.Combine(RepoRoot, "scripts", "install-service.ps1");

    private static string FindRepoRoot()
    {
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "scripts", "install-service.ps1")))
            dir = dir.Parent;
        return dir?.FullName ?? throw new InvalidOperationException("repo root with scripts\\install-service.ps1 not found");
    }

    /// <summary>Windows PowerShell 5.1 always; PowerShell 7 too when it is installed.</summary>
    public static IEnumerable<object[]> Engines()
    {
        yield return new object[] { "powershell.exe" };
        var pwsh = FindOnPath("pwsh.exe");
        if (pwsh != null) yield return new object[] { pwsh };
    }

    private static string? FindOnPath(string exe)
    {
        foreach (var p in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator))
        {
            try
            {
                var f = Path.Combine(p.Trim('"'), exe);
                if (File.Exists(f)) return f;
            }
            catch (ArgumentException) { }
        }
        return null;
    }

    private static string Q(string s) => "'" + s.Replace("'", "''") + "'";

    /// <summary>Dot-source the library, run <paramref name="body"/>, which must set $r.</summary>
    private static JsonElement Ps(string engine, string body)
    {
        var script = "$ErrorActionPreference = 'Stop'\n. " + Q(Lib) + "\n" + body +
                     "\nWrite-Output ('@@JSON@@' + (ConvertTo-Json -InputObject $r -Compress -Depth 4))\n";
        var psi = new ProcessStartInfo(engine)
        {
            Arguments = "-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " +
                        Convert.ToBase64String(Encoding.Unicode.GetBytes(script)),
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false,
            CreateNoWindow = true,
        };
        using var p = Process.Start(psi)!;
        var err = p.StandardError.ReadToEndAsync();
        var outp = p.StandardOutput.ReadToEndAsync();
        Assert.True(p.WaitForExit(120_000), "PowerShell did not finish in 120 s");
        var stdout = outp.Result;
        var line = stdout.Split('\n').Select(l => l.TrimEnd('\r')).LastOrDefault(l => l.StartsWith("@@JSON@@"));
        Assert.True(line != null, $"no JSON result. exit={p.ExitCode}\nstdout:\n{stdout}\nstderr:\n{err.Result}");
        return JsonDocument.Parse(line!.Substring("@@JSON@@".Length)).RootElement.Clone();
    }

    // Fake devices shaped like what Get-PnpDevice returns on the reference host (2026-12-03).
    private const string Fakes = @"
function New-Dev($name, $hw) { [pscustomobject]@{ FriendlyName = $name; HardwareID = @($hw) } }
$mtt1    = New-Dev 'Virtual Display Driver'                'Root\MttVDD'
$mtt2    = New-Dev 'Virtual Display Driver'                'Root\MttVDD'
$amyuni  = New-Dev 'USB Mobile Monitor Virtual Display'    'usbmmidd'
$sunshine= New-Dev 'Sunshine Virtual Display Driver'       'Root\SunshineVirtualDisplay'
$sudovda = New-Dev 'SudoMaker Virtual Display Adapter'     'root\sudomaker\sudovda'
";

    [Theory, MemberData(nameof(Engines))]
    public void FindsMttVddByHardwareId(string engine)
    {
        var j = Ps(engine, Fakes + @"
$all = @($amyuni, $mtt1, $mtt2, $sunshine, $sudovda)
$r = @{ installed = (Test-MttVddInstalled -Device $all); count = @(Get-MttVddDevice -Device $all).Count }");
        Assert.True(j.GetProperty("installed").GetBoolean());
        Assert.Equal(2, j.GetProperty("count").GetInt32());
    }

    [Theory, MemberData(nameof(Engines))]
    public void HardwareIdMatchIgnoresCase(string engine)
    {
        var j = Ps(engine, Fakes + @"
$upper = New-Dev 'Virtual Display Driver' 'ROOT\MTTVDD'
$r = @{ installed = (Test-MttVddInstalled -Device @($upper)) }");
        Assert.True(j.GetProperty("installed").GetBoolean());
    }

    /// <summary>
    /// The old prerequisites check matched on the device NAME, so these three made it say "Already
    /// installed". They must not count as MttVDD.
    /// </summary>
    [Theory, MemberData(nameof(Engines))]
    public void OtherVirtualDisplayDriversAreNotMttVdd(string engine)
    {
        var j = Ps(engine, Fakes + @"
$others = @($amyuni, $sunshine, $sudovda)
$r = @{ installed = (Test-MttVddInstalled -Device $others); count = @(Get-MttVddDevice -Device $others).Count }");
        Assert.False(j.GetProperty("installed").GetBoolean());
        Assert.Equal(0, j.GetProperty("count").GetInt32());
    }

    /// <summary>The name is never the test: a device NAMED like MttVDD with another hardware id is not it.</summary>
    [Theory, MemberData(nameof(Engines))]
    public void DeviceNameAloneDoesNotCount(string engine)
    {
        var j = Ps(engine, Fakes + @"
$lookalike = New-Dev 'Virtual Display Driver' 'Root\SomethingElse'
$r = @{ installed = (Test-MttVddInstalled -Device @($lookalike)) }");
        Assert.False(j.GetProperty("installed").GetBoolean());
    }

    [Theory, MemberData(nameof(Engines))]
    public void NoDevicesMeansNotInstalled(string engine)
    {
        var j = Ps(engine, @"
$r = @{ empty = (Test-MttVddInstalled -Device @()); nothing = (Test-MttVddInstalled -Device $null) }");
        Assert.False(j.GetProperty("empty").GetBoolean());
        Assert.False(j.GetProperty("nothing").GetBoolean());
    }

    /// <summary>
    /// Both scripts must use the shared check, not a private copy. A text check, because running either
    /// script means installing things; the logic itself is covered above.
    /// </summary>
    [Fact]
    public void BothScriptsUseTheSharedCheck()
    {
        var prereq = File.ReadAllText(Prereq);
        Assert.Contains("lib\\vdd-lib.ps1", prereq);
        Assert.Contains("Test-MttVddInstalled", prereq);
        // The name pattern that caused the false "Already installed" must not come back.
        Assert.DoesNotContain("VDD|Virtual Display|MTT", prereq);

        var service = File.ReadAllText(InstallService);
        Assert.Contains("prerequisites\\lib\\vdd-lib.ps1", service);
        Assert.Contains("Get-MttVddDevice", service);
    }
}
