// Graphics card fan control for AMD Radeon through AMD's own driver API (ADLX, MIT licensed SDK:
// github.com/GPUOpen-LibrariesAndSDKs/ADLX). The numbers passed to Call/Get are vtable slots, in the
// order the SDK headers declare the methods.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

sealed class AmdGpuFan
{
    [StructLayout(LayoutKind.Sequential)] struct Range { public int Min, Max, Step; }

    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int F0(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FOut(IntPtr self, out IntPtr p);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FIntOut(IntPtr self, out int v);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FByteOut(IntPtr self, out byte v);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FDblOut(IntPtr self, out double v);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FInt(IntPtr self, int v);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FByte(IntPtr self, byte v);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FPtr(IntPtr self, IntPtr p);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FPtrOut(IntPtr self, IntPtr a, out IntPtr p);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FPtrByteOut(IntPtr self, IntPtr a, out byte v);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FPtrIntOut(IntPtr self, IntPtr a, out int v);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FIdxOut(IntPtr self, uint i, out IntPtr p);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FRanges(IntPtr self, out Range a, out Range b);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int FQuery(IntPtr self, [MarshalAs(UnmanagedType.LPWStr)] string id, out IntPtr p);

    // System32 only, so a DLL lying somewhere else is never loaded.
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32), DllImport("amdadlx64.dll", CallingConvention = CallingConvention.Cdecl)] static extern int ADLXQueryFullVersion(out ulong v);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32), DllImport("amdadlx64.dll", CallingConvention = CallingConvention.Cdecl)] static extern int ADLXInitialize(ulong v, out IntPtr sys);
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32), DllImport("amdadlx64.dll", CallingConvention = CallingConvention.Cdecl)] static extern int ADLXTerminate();

    static T M<T>(IntPtr o, int slot) where T : class
    {
        return (T)(object)Marshal.GetDelegateForFunctionPointer(Marshal.ReadIntPtr(Marshal.ReadIntPtr(o), slot * IntPtr.Size), typeof(T));
    }
    static bool Ok(int r) { return r == 0 || r == 1 || r == 2; }
    static void Release(IntPtr o) { if (o != IntPtr.Zero) M<F0>(o, 1)(o); }
    static IntPtr Query(IntPtr o, string id)
    {
        IntPtr p;
        return o != IntPtr.Zero && Ok(M<FQuery>(o, 2)(o, id, out p)) ? p : IntPtr.Zero;
    }

    struct Point { public int Speed, Temp; }

    public string Name { get; private set; }
    public int Min { get; private set; }
    public int Max { get; private set; }
    IntPtr gpu, services, perf, fan;
    List<Point> original;
    bool wasFactory, zeroSupported, zeroOriginal, manual, leftBehind;

    public static List<AmdGpuFan> Find()
    {
        var found = new List<AmdGpuFan>();
        try
        {
            ulong v;
            IntPtr sys, list, services, perf;
            if (!Ok(ADLXQueryFullVersion(out v)) || !Ok(ADLXInitialize(v, out sys)) || sys == IntPtr.Zero) return found;
            if (!Ok(M<FOut>(sys, 1)(sys, out list)) || !Ok(M<FOut>(sys, 8)(sys, out services))) return found;
            if (!Ok(M<FOut>(sys, 9)(sys, out perf))) perf = IntPtr.Zero;
            uint n = (uint)M<F0>(list, 3)(list);
            for (uint i = 0; i < n && i < 16; ++i)
            {
                IntPtr gpu, raw, name;
                byte ok;
                int type;
                if (!Ok(M<FIdxOut>(list, 11)(list, i, out gpu)) || gpu == IntPtr.Zero) continue;
                if (!Ok(M<FIntOut>(gpu, 5)(gpu, out type)) || type != 2) continue;                          // 2 = discrete card
                if (!Ok(M<FPtrByteOut>(services, 10)(services, gpu, out ok)) || ok == 0) continue;           // manual fan tuning
                if (!Ok(M<FPtrOut>(services, 16)(services, gpu, out raw))) continue;
                IntPtr fan = Query(raw, "IADLXManualFanTuning");
                Release(raw);
                Range speed, temp;
                if (fan == IntPtr.Zero || !Ok(M<FRanges>(fan, 3)(fan, out speed, out temp)) || speed.Max <= speed.Min) continue;
                var g = new AmdGpuFan { gpu = gpu, services = services, perf = perf, fan = fan, Min = speed.Min, Max = speed.Max };
                g.Name = Ok(M<FOut>(gpu, 7)(gpu, out name)) ? Marshal.PtrToStringAnsi(name) : "AMD graphics card";
                found.Add(g);
            }
        }
        catch (DllNotFoundException) { }
        catch (EntryPointNotFoundException) { }
        return found;
    }

    static List<Point> Read(IntPtr list)
    {
        var r = new List<Point>();
        uint n = (uint)M<F0>(list, 3)(list);
        for (uint i = 0; i < n && i < 32; ++i)
        {
            IntPtr s;
            var p = new Point();
            if (!Ok(M<FIdxOut>(list, 11)(list, i, out s)) || s == IntPtr.Zero) return null;
            bool ok = Ok(M<FIntOut>(s, 3)(s, out p.Speed)) && Ok(M<FIntOut>(s, 5)(s, out p.Temp));
            Release(s);
            if (!ok) return null;
            r.Add(p);
        }
        return r.Count > 0 ? r : null;
    }

    bool Write(List<Point> points)
    {
        IntPtr list;
        if (!Ok(M<FOut>(fan, 5)(fan, out list)) || list == IntPtr.Zero) return false;
        try
        {
            if ((uint)M<F0>(list, 3)(list) != points.Count) return false;
            for (int i = 0; i < points.Count; ++i)
            {
                IntPtr s;
                if (!Ok(M<FIdxOut>(list, 11)(list, (uint)i, out s)) || s == IntPtr.Zero) return false;
                bool ok = Ok(M<FInt>(s, 4)(s, points[i].Speed)) && Ok(M<FInt>(s, 6)(s, points[i].Temp));
                Release(s);
                if (!ok) return false;
            }
            int bad;
            return Ok(M<FPtrIntOut>(fan, 6)(fan, list, out bad)) && Ok(M<FPtr>(fan, 7)(fan, list));
        }
        finally { Release(list); }
    }

    static bool Flat(List<Point> c) { return c.Count > 1 && c.TrueForAll(p => p.Speed == c[0].Speed); }

    List<Point> Current()
    {
        IntPtr list;
        if (!Ok(M<FOut>(fan, 4)(fan, out list)) || list == IntPtr.Zero) return null;
        try { return Read(list); } finally { Release(list); }
    }

    // Remembers the card's own fan curve, so it can be put back exactly.
    bool Remember()
    {
        if (original != null) return true;
        IntPtr list;
        byte b;
        List<Point> now = Current();
        if (now == null) return false;
        wasFactory = Ok(M<FPtrByteOut>(services, 4)(services, gpu, out b)) && b != 0;
        zeroSupported = Ok(M<FByteOut>(fan, 8)(fan, out b)) && b != 0;
        zeroOriginal = zeroSupported && Ok(M<FByteOut>(fan, 9)(fan, out b)) && b != 0;
        leftBehind = Flat(now);
        if (leftBehind)
        {
            // One speed at every temperature is what this helper sets: left behind by a crash or power
            // cut. The card's defaults are the right thing to go back to then.
            IntPtr f1 = Query(fan, "IADLXManualFanTuning1");
            if (f1 != IntPtr.Zero)
            {
                if (Ok(M<FOut>(f1, 23)(f1, out list)) && list != IntPtr.Zero) { now = Read(list) ?? now; Release(list); }
                if (zeroSupported && Ok(M<FByteOut>(f1, 27)(f1, out b))) zeroOriginal = b != 0;
                Release(f1);
            }
        }
        original = now;
        return true;
    }

    public bool Set(int percent)
    {
        if (!Remember()) return false;
        percent = Math.Max(Min, Math.Min(Max, percent));
        if (zeroSupported) M<FByte>(fan, 10)(fan, 0);                // otherwise the fan may stop at low temperatures
        var flat = new List<Point>();
        foreach (Point p in original) flat.Add(new Point { Speed = percent, Temp = p.Temp });
        manual = true;
        return Write(flat);
    }

    public bool Auto()
    {
        if (!manual) return true;
        bool ok = wasFactory ? Ok(M<FPtr>(services, 5)(services, gpu)) : Write(original);
        if (!ok) ok = Write(original);
        if (zeroSupported) M<FByte>(fan, 10)(fan, (byte)(zeroOriginal ? 1 : 0));
        if (ok && !Flat(original))                                  // look: is our one-speed curve really gone?
        {
            List<Point> now = Current();
            ok = now != null && !Flat(now);
        }
        if (ok) manual = false;
        return ok;
    }

    // After a crash: puts the card's own curve back if ours is still there.
    public bool Recover()
    {
        if (!Remember()) return false;
        if (!leftBehind) return !manual || Auto();
        manual = true;
        if (Flat(original)) wasFactory = true;                      // its defaults are unknown: full tuning reset
        if (!Auto()) return false;
        original = null;                                            // read the real curve before the next change
        return true;
    }

    public void Metrics(out float? temp, out float? rpm)
    {
        temp = rpm = null;
        IntPtr m;
        double t;
        int r;
        if (perf == IntPtr.Zero || !Ok(M<FPtrOut>(perf, 18)(perf, gpu, out m)) || m == IntPtr.Zero) return;
        if (Ok(M<FDblOut>(m, 7)(m, out t)) && t > 0 && t < 130) temp = (float)t;
        if (Ok(M<FIntOut>(m, 11)(m, out r)) && r >= 0 && r < 20000) rpm = r;
        Release(m);
    }

    // For --list: shows the current curve without changing it.
    public string Describe()
    {
        IntPtr list;
        byte factory;
        string s = Name + ", allowed " + Min + "-" + Max + " %, at factory settings: " + (Ok(M<FPtrByteOut>(services, 4)(services, gpu, out factory)) ? (factory != 0).ToString() : "?");
        if (Ok(M<FOut>(fan, 4)(fan, out list)) && list != IntPtr.Zero)
        {
            foreach (Point p in Read(list) ?? new List<Point>()) s += ", " + p.Temp + "C=" + p.Speed + "%";
            Release(list);
        }
        float? t, r;
        Metrics(out t, out r);
        return s + ", now " + t + " C, " + r + " RPM";
    }
}
