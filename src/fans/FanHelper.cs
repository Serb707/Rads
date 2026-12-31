// Fan control helper for SerbiaWare Vibrance. Runs as administrator (the fan chip needs it) and does
// nothing except: report fans and temperatures, and set the speed of a listed fan within safe limits.
// When the app closes, crashes or disconnects, every fan goes back to automatic (BIOS / driver) control.
//   FanHelper.exe <pipe name> <app process id>     normal use, started by the app
//   FanHelper.exe --list [file]                    write what is found, change nothing
// Exit codes: 0 fine, 2 wrong arguments, 3 another helper is running, 4 a fan could not be given back,
//             5 a restart of the PC is needed to give fans back, 6 error, but every fan was given back.
//             Never 1: that is what Task Manager leaves when it ends a program.
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Pipes;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using LibreHardwareMonitor.Hardware;

static class FanHelper
{
    const float MinFan = 30, MinPump = 60, MinBlind = 50;   // lowest speeds allowed, in percent
    const float CpuHot = 86, CpuCool = 76, GpuHot = 80, GpuCool = 70;
    const float MinStuck = 60;                              // for fans a crashed helper left at a fixed speed

    // LibreHardwareMonitor applies the stored value for a moment when a fan switches to manual. Its
    // default is 0 %, which would stop the fan, so this reports 100 % as the stored value instead.
    sealed class SafeSettings : ISettings
    {
        public bool Contains(string name) { return false; }
        public string GetValue(string name, string value) { return name.EndsWith("/control/value", StringComparison.Ordinal) ? "100" : value; }
        public void SetValue(string name, string value) { }
        public void Remove(string name) { }
    }

    sealed class Fan
    {
        public string Id, Name;
        public bool Gpu, Seen;
        public float Min = MinFan;
        public Func<float?> Rpm, Percent;
        public Action<float> Set;
        public Action Auto, Recover;
        public float? Wanted;       // what the user asked for, null = automatic
        public float Applied = -1;  // -1 = automatic
        public int SentAt, Errors;
        public bool Force;          // send again even if nothing changed
        public bool Recovering;     // left behind by a crashed helper, give it back with Recover
        public bool Stuck;          // same, but only a restart of the PC can give it back
        public readonly StallGuard Stall = new StallGuard();
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetNamedPipeServerProcessId(IntPtr pipe, out uint pid);
    [DllImport("kernel32.dll")] static extern ulong GetTickCount64();
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr process, uint code);

    static readonly List<Fan> fans = new List<Fan>();
    static readonly List<IHardware> hardware = new List<IHardware>();
    static List<AmdGpuFan> amd = new List<AmdGpuFan>();
    static Computer computer;
    static readonly object gate = new object();
    static volatile bool closing, opened;
    static bool closed, markerRead;
    static int pass;                                        // goes up while the helper is making progress
    static Mutex single, bus;
    static readonly Dictionary<string, float> lost = new Dictionary<string, float>();   // in the marker, but not found now
    // Next to our own folder, because that one is replaced by updates. Only administrators can write there.
    static readonly string markerFile = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(typeof(FanHelper).Assembly.Location)) ?? "", "set-by-rads.txt");

    static bool IsGpu(IHardware h) { return h.HardwareType == HardwareType.GpuAmd || h.HardwareType == HardwareType.GpuNvidia || h.HardwareType == HardwareType.GpuIntel; }

    // The library silently skips a write when another program keeps the motherboard's bus busy. Holding
    // the bus here first makes sure the write happens, or that we know it did not.
    static void OnBus(bool gpu, Action write)
    {
        if (gpu || bus == null) { write(); return; }
        bool mine;
        try { mine = bus.WaitOne(300); } catch (AbandonedMutexException) { mine = true; }
        if (!mine) throw new TimeoutException("The motherboard is busy");
        try { write(); } finally { bus.ReleaseMutex(); }
    }

    static void SetControl(IControl c, float v)
    {
        c.SetSoftware(c.ControlMode == ControlMode.Software ? FanLogic.Repeat(c.SoftwareValue, v) : v);
    }

    static void AddHardware(IHardware h)
    {
        hardware.Add(h);
        if (h.HardwareType != HardwareType.GpuAmd || amd.Count == 0)          // Radeon cards go through AMD's API
            foreach (ISensor s in h.Sensors.Where(x => x.SensorType == SensorType.Control && x.Control != null))
            {
                ISensor control = s, rpm = h.Sensors.FirstOrDefault(x => x.SensorType == SensorType.Fan && x.Index == control.Index);
                bool gpu = IsGpu(h);
                fans.Add(new Fan
                {
                    Id = s.Identifier.ToString(), Name = IsGpu(h) ? h.Name : s.Name, Gpu = IsGpu(h),
                    Min = FanLogic.IsPump(s.Name) || (rpm != null && FanLogic.IsPump(rpm.Name)) ? MinPump : MinFan,
                    Rpm = () => rpm == null ? null : rpm.Value, Percent = () => control.Value,
                    Set = v => OnBus(gpu, () => SetControl(control.Control, v)),
                    Auto = () => OnBus(gpu, control.Control.SetDefault), Recover = () => OnBus(gpu, control.Control.SetDefault)
                });
            }
        foreach (IHardware sub in h.SubHardware) { sub.Update(); AddHardware(sub); }
    }

    static readonly Dictionary<AmdGpuFan, float?[]> amdNow = new Dictionary<AmdGpuFan, float?[]>();   // temperature, RPM

    static void Update()
    {
        foreach (IHardware h in hardware) h.Update();
        foreach (AmdGpuFan a in amd)
        {
            float? t, r;
            a.Metrics(out t, out r);
            amdNow[a] = new[] { t, r };
        }
    }

    static void Open()
    {
        amd = AmdGpuFan.Find();
        computer = new Computer(new SafeSettings()) { IsMotherboardEnabled = true, IsGpuEnabled = true, IsCpuEnabled = true, IsControllerEnabled = true };
        computer.Open();
        try { bus = Mutex.OpenExisting("Global\\Access_ISABUS.HTP.Method"); } catch (Exception) { }     // the library's own lock
        foreach (IHardware h in computer.Hardware) { h.Update(); AddHardware(h); }
        for (int i = 0; i < amd.Count; ++i)
        {
            AmdGpuFan a = amd[i];
            fans.Add(new Fan
            {
                Id = "/adlx/" + i, Name = a.Name, Gpu = true, Min = Math.Max(MinFan, a.Min),
                Rpm = () => amdNow.ContainsKey(a) ? amdNow[a][1] : null, Percent = () => null,
                Set = v => { if (!a.Set((int)v)) throw new InvalidOperationException("AMD driver refused"); },
                Auto = () => { if (!a.Auto()) throw new InvalidOperationException("AMD driver refused"); },
                Recover = () => { if (!a.Recover()) throw new InvalidOperationException("AMD driver refused"); }
            });
        }
        Update();
    }

    static float? Max(float? a, float? b) { return a == null ? b : b == null ? a : Math.Max(a.Value, b.Value); }

    static float? CpuTemp()
    {
        float? max = null;
        foreach (IHardware h in hardware.Where(x => x.HardwareType == HardwareType.Cpu))
            foreach (ISensor s in h.Sensors)
                if (s.SensorType == SensorType.Temperature && s.Value > 0 && s.Value < 130 && s.Name.IndexOf("Distance", StringComparison.Ordinal) < 0)
                    max = Max(max, s.Value);
        return max;
    }

    static float? GpuTemp()
    {
        float? max = null;
        foreach (var a in amdNow.Values) max = Max(max, a[0]);
        foreach (IHardware h in hardware.Where(x => IsGpu(x) && (x.HardwareType != HardwareType.GpuAmd || amd.Count == 0)))
            foreach (ISensor s in h.Sensors)
                if (s.SensorType == SensorType.Temperature && s.Value > 0 && s.Value < 130 && (s.Name == "GPU Core" || s.Name == "GPU Package"))
                    max = Max(max, s.Value);
        return max;
    }

    static long BootTime(long up) { return (long)(DateTime.UtcNow - new DateTime(1970, 1, 1)).TotalMilliseconds - up; }

    // Writes down which fans are set, or removes the file when there are none. A disk problem must never
    // get in the way of the fans, so errors are ignored.
    static void SaveMarker()
    {
        if (!markerRead) return;                            // never drop what an earlier helper wrote unread
        try
        {
            var m = new Marker { Up = (long)GetTickCount64() };
            m.Boot = BootTime(m.Up);
            foreach (var s in lost) m.Speeds[s.Key] = s.Value;
            foreach (Fan f in fans) if (f.Applied >= 0) m.Speeds[f.Id] = f.Applied;
            if (m.Speeds.Count == 0) { File.Delete(markerFile); return; }
            byte[] bytes = new UTF8Encoding(false).GetBytes(m.Text());
            using (var o = new FileStream(markerFile, FileMode.Create, FileAccess.Write, FileShare.Read, 4096, FileOptions.WriteThrough)) o.Write(bytes, 0, bytes.Length);
        }
        catch (Exception) { }
    }

    // If the last helper died before giving the fans back, a graphics card can be reset right away. The
    // motherboard chip only knows its automatic mode again after a restart, so those fans are kept fast.
    static void Recover()
    {
        Marker old;
        try { old = Marker.Parse(File.Exists(markerFile) ? File.ReadAllText(markerFile) : ""); }
        catch (Exception) { old = new Marker(); }
        long up = (long)GetTickCount64();
        bool same = old.SameBoot(up, BootTime(up));
        foreach (var s in old.Speeds)
        {
            Fan f = fans.FirstOrDefault(x => x.Id == s.Key);
            if (f == null) { if (same) lost[s.Key] = s.Value; }
            else if (f.Gpu)
            {
                f.Applied = s.Value;
                f.Recovering = true;
                try { GiveBack(f); } catch { }                                              // the main loop tries again
            }
            else if (same && FanLogic.StillSet(f.Percent(), s.Value)) { f.Applied = s.Value; f.Stuck = f.Force = true; }
        }
        markerRead = true;
        SaveMarker();
    }

    static void GiveBack(Fan f)
    {
        if (f.Recovering) f.Recover(); else f.Auto();
        f.Recovering = false;
        f.Applied = -1;
    }

    // Gives every fan back. Fans that need a restart stay at their raised speed: "automatic" would only
    // put back the fixed speed the crashed helper had set.
    static void Restore()
    {
        closing = true;
        bool locked = Monitor.TryEnter(gate, 2000);                 // the main loop may hang while holding it
        try
        {
            foreach (Fan f in fans)
                for (int i = 0; i < 5 && f.Applied >= 0 && !f.Stuck; ++i)
                {
                    Interlocked.Increment(ref pass);
                    try { GiveBack(f); } catch { Thread.Sleep(100); }
                }
            SaveMarker();
            if (closed || fans.Exists(f => f.Applied >= 0)) return;  // closing would reset stuck fans too
            closed = true;
            try { if (computer != null) computer.Close(); } catch { }
        }
        finally { if (locked) Monitor.Exit(gate); }
    }

    static int ExitCode(int code)
    {
        return fans.Exists(f => f.Applied >= 0 && !f.Stuck) ? 4 : fans.Exists(f => f.Stuck) ? 5 : code;
    }

    // If a driver call hangs, the main loop can no longer look after the fans: give them back and leave.
    static void Watch()
    {
        var dog = new Watchdog();
        for (;;)
        {
            Thread.Sleep(1000);
            if (!dog.Expired(Volatile.Read(ref pass), opened ? 8 : 60)) continue;
            var t = new Thread(() => { try { Restore(); } catch { } }) { IsBackground = true };
            t.Start();
            t.Join(6000);
            TerminateProcess(GetCurrentProcess(), (uint)ExitCode(6));    // Exit() could hang on the same call
        }
    }

    // Two helpers would fight over the fans. The old one gets a moment to finish; ends with the process.
    static bool OnlyOne()
    {
        try
        {
            single = new Mutex(false, "Global\\RadsFanHelper");
            return single.WaitOne(10000);
        }
        catch (AbandonedMutexException) { return true; }
        catch (UnauthorizedAccessException) { return false; }
    }

    static void Apply(Fan f, float? target, bool hot)
    {
        lock (gate)
        {
            if (closing) return;
            if (target == null)
            {
                if (f.Applied < 0) return;
                GiveBack(f);
                SaveMarker();
            }
            else if (FanLogic.ShouldSend(f.Applied, target.Value, unchecked(Environment.TickCount - f.SentAt), hot, f.Force))
            {
                bool changed = f.Applied != target.Value;
                f.Applied = target.Value;       // first, so that it is put back even if setting it fails halfway
                if (changed) SaveMarker();
                f.Set(target.Value);
                f.SentAt = Environment.TickCount;
                f.Force = false;
                f.Errors = 0;
            }
        }
    }

    static string N(float? v) { return v.HasValue ? v.Value.ToString("0", CultureInfo.InvariantCulture) : "-1"; }

    static void List(string file)
    {
        var o = new StringBuilder();
        Open();
        Thread.Sleep(1100);
        Update();
        foreach (IHardware h in hardware)
        {
            o.AppendLine(h.HardwareType + " | " + h.Name);
            foreach (ISensor s in h.Sensors.Where(x => x.SensorType == SensorType.Fan || x.SensorType == SensorType.Control || x.SensorType == SensorType.Temperature))
                o.AppendLine("   " + s.SensorType + " #" + s.Index + " " + s.Name + " = " + s.Value + (s.Control != null ? "  [controllable]" : ""));
        }
        foreach (AmdGpuFan a in amd) o.AppendLine("AMD driver | " + a.Describe());
        o.AppendLine("CPU " + N(CpuTemp()) + " C, GPU " + N(GpuTemp()) + " C");
        Restore();
        if (file != null) File.WriteAllText(file, o.ToString()); else Console.Write(o);
    }

    static int Main(string[] args)
    {
        if (args.Length >= 1 && args[0] == "--list") { if (!OnlyOne()) return 3; List(args.Length > 1 ? args[1] : null); return 0; }
        int appId;
        if (args.Length != 2 || !int.TryParse(args[1], out appId)) return 2;

        AppDomain.CurrentDomain.UnhandledException += (o, e) => { Restore(); TerminateProcess(GetCurrentProcess(), (uint)ExitCode(6)); };
        AppDomain.CurrentDomain.ProcessExit += (o, e) => Restore();
        int code;
        try { code = Run(args[0], appId); }
        catch (IOException) { code = 0; }                   // the app went away
        catch (Exception) { code = 6; }
        Restore();
        return ExitCode(code);
    }

    static int Run(string pipeName, int appId)
    {
        using (Process app = Process.GetProcessById(appId))
        using (var pipe = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut, PipeOptions.Asynchronous))
        {
            pipe.Connect(5000);
            uint server;
            if (!GetNamedPipeServerProcessId(pipe.SafePipeHandle.DangerousGetHandle(), out server) || server != appId) return 0;

            if (!OnlyOne()) return 3;
            new Thread(Watch) { IsBackground = true }.Start();
            Open();
            Interlocked.Increment(ref pass);
            opened = true;
            Recover();
            var commands = new ConcurrentQueue<string>();
            bool gone = false;
            var wake = new AutoResetEvent(false);
            var reader = new Thread(() =>
            {
                try
                {
                    var r = new StreamReader(pipe, new UTF8Encoding(false));
                    for (string line; (line = r.ReadLine()) != null;) { commands.Enqueue(line); wake.Set(); }
                }
                catch { }
                Volatile.Write(ref gone, true);
                wake.Set();
            });
            reader.IsBackground = true;
            reader.Start();

            HeatLatch cpuHeat = new HeatLatch(CpuHot, CpuCool), gpuHeat = new HeatLatch(GpuHot, GpuCool);
            int stallCheck = Environment.TickCount;
            while (!Volatile.Read(ref gone) && !app.HasExited)
            {
                Interlocked.Increment(ref pass);
                for (string c; commands.TryDequeue(out c);)
                {
                    string[] p = c.Split('\t');
                    if (p[0] == "Q") return 0;
                    if (p[0] == "R")                                                        // after sleep: set everything again
                    {
                        foreach (Fan x in fans) { x.Force = true; x.Stall.Restart(); }
                        continue;
                    }
                    Fan f = p.Length >= 2 ? fans.FirstOrDefault(x => x.Id == p[1]) : null;
                    int v;
                    if (f == null) continue;
                    if (p[0] == "A") f.Wanted = null;
                    else if (p[0] == "S" && p.Length == 3 && int.TryParse(p[2], NumberStyles.Integer, CultureInfo.InvariantCulture, out v))
                    {
                        float want = Math.Max(f.Min, Math.Min(100, v));
                        if (f.Wanted != want) f.Stall.Clear();
                        f.Wanted = want;
                    }
                }

                Update();
                float? cpu = CpuTemp(), gpu = GpuTemp();
                cpuHeat.Update(cpu);
                gpuHeat.Update(gpu);
                bool hot = cpuHeat.Hot || gpuHeat.Hot;
                bool second = unchecked(Environment.TickCount - stallCheck) >= 900;         // commands wake this loop early
                if (second) stallCheck = Environment.TickCount;

                var o = new StringBuilder();
                o.Append("T\t").Append(N(cpu)).Append('\t').Append(N(gpu)).Append('\t').Append(hot ? 1 : 0)
                 .Append('\t').Append(lost.Count > 0 || fans.Exists(x => x.Stuck) ? 1 : 0).Append('\n');
                foreach (Fan f in fans)
                {
                    float? target = f.Wanted, rpm = f.Rpm();
                    if (second) f.Stall.Update(rpm, f.Applied >= 0 && (target != null || f.Stuck));
                    if (f.Stuck) target = Math.Max(target ?? 0, MinStuck);
                    if (target != null)
                    {
                        if (hot || f.Stall.Stalled) target = 100;                           // overheating beats any setting
                        else if ((f.Gpu ? gpu : cpu) == null) target = Math.Max(target.Value, MinBlind);
                    }
                    bool failed = false;
                    bool repeat = target != null && f.Applied == target.Value;
                    try { Apply(f, target, hot); }
                    catch
                    {
                        if (target != null && (repeat || f.Stuck) && ++f.Errors < 3) f.Force = true;   // a hiccup while repeating
                        else
                        {
                            failed = true;                                                  // back to automatic rather than half set
                            f.Wanted = null;
                            if (!f.Stuck) try { Apply(f, null, hot); } catch { }
                        }
                    }
                    if (rpm > 0) f.Seen = true;
                    if (!f.Seen && !f.Gpu && f.Wanted == null) continue;                    // nothing plugged in there
                    o.Append("F\t").Append(f.Id).Append('\t').Append(f.Name.Replace('\t', ' ')).Append('\t').Append(N(rpm)).Append('\t')
                     .Append(N(f.Applied >= 0 ? f.Applied : f.Percent())).Append('\t').Append(N(f.Min)).Append('\t').Append(failed ? 1 : 0)
                     .Append('\t').Append(f.Stall.Stalled ? 1 : 0).Append('\n');
                }
                o.Append("E\n");
                byte[] bytes = new UTF8Encoding(false).GetBytes(o.ToString());
                pipe.Write(bytes, 0, bytes.Length);
                wake.WaitOne(1000);
            }
            return 0;
        }
    }
}
