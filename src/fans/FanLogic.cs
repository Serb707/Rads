// The decisions of the fan helper, without any hardware, so they can be tested with made-up readings.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

// Overheat protection for one temperature. A reading that goes missing never ends it.
sealed class HeatLatch
{
    readonly float on, off;
    public bool Hot { get; private set; }
    public HeatLatch(float on, float off) { this.on = on; this.off = off; }
    public void Update(float? temp)
    {
        if (temp >= on) Hot = true;
        else if (temp < off) Hot = false;                       // false when there is no reading
    }
}

// Notices a fan that was spinning and then reads 0 RPM three times in a row while we control it.
sealed class StallGuard
{
    bool spun;
    int zeros;
    public bool Stalled { get; private set; }                   // stays on until the user picks another speed
    public void Clear() { zeros = 0; Stalled = false; }
    public void Restart() { zeros = 0; }                        // after sleep the fan needs a moment
    public void Update(float? rpm, bool controlled)
    {
        if (!controlled) { spun = rpm > 0; Clear(); }           // on automatic, fans may stop by design
        else if (rpm > 0) { spun = true; zeros = 0; }
        else if (rpm == 0 && spun && ++zeros >= 3) Stalled = true;
    }
}

// Counts seconds without progress. Counting instead of comparing clocks ignores time spent asleep.
sealed class Watchdog
{
    int seen, misses;
    public bool Expired(int pass, int limit)
    {
        misses = pass == seen ? misses + 1 : 0;
        seen = pass;
        return misses >= limit;
    }
}

// The list of fans that were set and not given back yet, kept on disk in case the helper dies.
sealed class Marker
{
    public long Up, Boot;                                       // ms since boot, and the boot time in ms
    public readonly Dictionary<string, float> Speeds = new Dictionary<string, float>();

    public static Marker Parse(string text)
    {
        var m = new Marker { Boot = long.MinValue };
        foreach (string line in text.Split('\n'))
        {
            string[] p = line.TrimEnd('\r').Split('\t');
            float v;
            if (p.Length == 3 && p[0] == "B") { long.TryParse(p[1], out m.Up); if (!long.TryParse(p[2], out m.Boot)) m.Boot = long.MinValue; }
            else if (p.Length == 3 && p[0] == "F" && float.TryParse(p[2], NumberStyles.Float, CultureInfo.InvariantCulture, out v)) m.Speeds[p[1]] = v;
        }
        return m;
    }
    public string Text()
    {
        var o = new StringBuilder("B\t" + Up + "\t" + Boot + "\n");
        foreach (var s in Speeds) o.Append("F\t" + s.Key + "\t" + s.Value.ToString("0.#", CultureInfo.InvariantCulture) + "\n");
        return o.ToString();
    }
    // A restart resets the motherboard's fan chip. When in doubt this says it is still the same session.
    public bool SameBoot(long up, long boot) { return Boot == long.MinValue || (up >= Up && Math.Abs(boot - Boot) < 600000); }
}

static class FanLogic
{
    public const int ResendMs = 5000;

    public static bool ShouldSend(float applied, float target, int msSinceSent, bool hot, bool force)
    {
        return force || hot || applied < 0 || Math.Abs(applied - target) > 0.4f || msSinceSent < 0 || msSinceSent >= ResendMs;
    }

    // LibreHardwareMonitor ignores a value equal to the last one, so a repeat has to differ a little.
    public static float Repeat(float last, float v) { return last != v ? v : v < 100 ? v + 0.01f : v - 0.01f; }

    public static bool IsPump(string name)
    {
        foreach (string s in new[] { "pump", "aio", "water" })
            if (name != null && name.IndexOf(s, StringComparison.OrdinalIgnoreCase) >= 0) return true;
        return false;
    }

    // After a crash: is the fan still at the speed we gave it?
    public static bool StillSet(float? now, float speed) { return now == null || Math.Abs(now.Value - speed) <= 3; }
}