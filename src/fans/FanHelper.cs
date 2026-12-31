// Fan control helper for SerbiaWare Vibrance. Runs as administrator (the fan chip needs it) and does
// nothing except: report fans and temperatures, and set the speed of a listed fan within safe limits.
// When the app closes, crashes or disconnects, every fan goes back to automatic (BIOS / driver) control.
//   FanHelper.exe <pipe name> <app process id>     normal use, started by the app
//   FanHelper.exe --list [file]                    write what is found, change nothing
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
    const float CpuHot = 86, CpuCool = 76, GpuHot = 86, GpuCool = 76;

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
        public Action Auto;
        public float? Wanted;       // what the user asked for, null = automatic
        public float Applied = -1;  // -1 = automatic
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetNamedPipeServerProcessId(IntPtr pipe, out uint pid);

    static readonly List<Fan> fans = new List<Fan>();
    static readonly List<IHardware> hardware = new List<IHardware>();
    static List<AmdGpuFan> amd = new List<AmdGpuFan>();
    static Computer computer;
    static readonly object gate = new object();
    static bool restored;

    static bool IsGpu(IHardware h) { return h.HardwareType == HardwareType.GpuAmd || h.HardwareType == HardwareType.GpuNvidia || h.HardwareType == HardwareType.GpuIntel; }

    static void AddHardware(IHardware h)
    {
        hardware.Add(h);
        if (h.HardwareType != HardwareType.GpuAmd || amd.Count == 0)          // Radeon cards go through AMD's API
            foreach (ISensor s in h.Sensors.Where(x => x.SensorType == SensorType.Control && x.Control != null))
            {
                ISensor control = s, rpm = h.Sensors.FirstOrDefault(x => x.SensorType == SensorType.Fan && x.Index == control.Index);
                fans.Add(new Fan
                {
                    Id = s.Identifier.ToString(), Name = IsGpu(h) ? h.Name : s.Name, Gpu = IsGpu(h),
                    Min = s.Name.IndexOf("pump", StringComparison.OrdinalIgnoreCase) >= 0 ? MinPump : MinFan,
                    Rpm = () => rpm == null ? null : rpm.Value, Percent = () => control.Value,
                    Set = v => control.Control.SetSoftware(v), Auto = () => control.Control.SetDefault()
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
        foreach (IHardware h in computer.Hardware) { h.Update(); AddHardware(h); }
        for (int i = 0; i < amd.Count; ++i)
        {
            AmdGpuFan a = amd[i];
            fans.Add(new Fan
            {
                Id = "/adlx/" + i, Name = a.Name, Gpu = true, Min = Math.Max(MinFan, a.Min),
                Rpm = () => amdNow.ContainsKey(a) ? amdNow[a][1] : null, Percent = () => null,
                Set = v => { if (!a.Set((int)v)) throw new InvalidOperationException("AMD driver refused"); },
                Auto = () => { if (!a.Auto()) throw new InvalidOperationException("AMD driver refused"); }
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

    static void Restore()
    {
        lock (gate)
        {
            if (restored) return;
            restored = true;
            foreach (Fan f in fans)
                for (int i = 0; i < 5 && f.Applied >= 0; ++i)
                    try { f.Auto(); f.Applied = -1; } catch { Thread.Sleep(100); }
            try { if (computer != null) computer.Close(); } catch { }
        }
    }

    static void Apply(Fan f, float? target)
    {
        lock (gate)
        {
            if (restored) return;
            if (target == null)
            {
                if (f.Applied < 0) return;
                f.Auto();
                f.Applied = -1;
            }
            else if (f.Applied < 0 || Math.Abs(f.Applied - target.Value) > 0.4f)
            {
                f.Applied = target.Value;       // first, so that it is put back even if setting it fails halfway
                f.Set(target.Value);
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
        if (args.Length >= 1 && args[0] == "--list") { List(args.Length > 1 ? args[1] : null); return 0; }
        int appId;
        if (args.Length != 2 || !int.TryParse(args[1], out appId)) return 2;

        AppDomain.CurrentDomain.UnhandledException += (o, e) => Restore();
        AppDomain.CurrentDomain.ProcessExit += (o, e) => Restore();
        try { Run(args[0], appId); return 0; }
        catch (IOException) { return 0; }                   // the app went away
        catch (Exception) { return 1; }
        finally { Restore(); }
    }

    static void Run(string pipeName, int appId)
    {
        using (Process app = Process.GetProcessById(appId))
        using (var pipe = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut, PipeOptions.Asynchronous))
        {
            pipe.Connect(5000);
            uint server;
            if (!GetNamedPipeServerProcessId(pipe.SafePipeHandle.DangerousGetHandle(), out server) || server != appId) return;

            Open();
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

            bool hot = false;
            while (!Volatile.Read(ref gone) && !app.HasExited)
            {
                for (string c; commands.TryDequeue(out c);)
                {
                    string[] p = c.Split('\t');
                    if (p[0] == "Q") return;
                    if (p[0] == "R")                                                        // after sleep: set everything again
                    {
                        foreach (Fan x in fans) if (x.Applied >= 0) try { Apply(x, null); } catch { }
                        continue;
                    }
                    Fan f = p.Length >= 2 ? fans.FirstOrDefault(x => x.Id == p[1]) : null;
                    int v;
                    if (f == null) continue;
                    if (p[0] == "A") f.Wanted = null;
                    else if (p[0] == "S" && p.Length == 3 && int.TryParse(p[2], NumberStyles.Integer, CultureInfo.InvariantCulture, out v))
                        f.Wanted = Math.Max(f.Min, Math.Min(100, v));
                }

                Update();
                float? cpu = CpuTemp(), gpu = GpuTemp();
                if (cpu >= CpuHot || gpu >= GpuHot) hot = true;
                else if ((cpu == null || cpu < CpuCool) && (gpu == null || gpu < GpuCool)) hot = false;

                var o = new StringBuilder();
                o.Append("T\t").Append(N(cpu)).Append('\t').Append(N(gpu)).Append('\t').Append(hot ? 1 : 0).Append('\n');
                foreach (Fan f in fans)
                {
                    float? target = f.Wanted;
                    if (target != null)
                    {
                        if (hot) target = 100;                                              // overheating beats any setting
                        else if ((f.Gpu ? gpu : cpu) == null) target = Math.Max(target.Value, MinBlind);
                    }
                    bool failed = false;
                    try { Apply(f, target); }
                    catch
                    {
                        failed = true;                                                      // back to automatic rather than half set
                        f.Wanted = null;
                        try { Apply(f, null); } catch { }
                    }

                    float? rpm = f.Rpm();
                    if (rpm > 0) f.Seen = true;
                    if (!f.Seen && !f.Gpu && f.Wanted == null) continue;                    // nothing plugged in there
                    o.Append("F\t").Append(f.Id).Append('\t').Append(f.Name.Replace('\t', ' ')).Append('\t').Append(N(rpm)).Append('\t')
                     .Append(N(f.Applied >= 0 ? f.Applied : f.Percent())).Append('\t').Append(N(f.Min)).Append('\t').Append(failed ? 1 : 0).Append('\n');
                }
                o.Append("E\n");
                byte[] bytes = new UTF8Encoding(false).GetBytes(o.ToString());
                pipe.Write(bytes, 0, bytes.Length);
                wake.WaitOne(1000);
            }
        }
    }
}
