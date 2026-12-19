using Twist.App.Services;
using Twist.Native;
using Xunit;

namespace Twist.Tests;

// The CW of beacons (libcw) through the binding and the receiver, on
// cycles made here as the TWIST-Keyer sends them: "CALL LOC  " twice at
// 15 wpm (unit 80 ms; 3 units between letters, 7 between words), then a
// carrier of 32 s.
public class CwTests
{
    static readonly Dictionary<char, string> Morse = new()
    {
        ['A'] = ".-", ['B'] = "-...", ['C'] = "-.-.", ['D'] = "-..", ['E'] = ".", ['F'] = "..-.", ['G'] = "--.",
        ['H'] = "....", ['I'] = "..", ['J'] = ".---", ['K'] = "-.-", ['L'] = ".-..", ['M'] = "--", ['N'] = "-.",
        ['O'] = "---", ['P'] = ".--.", ['Q'] = "--.-", ['R'] = ".-.", ['S'] = "...", ['T'] = "-", ['U'] = "..-",
        ['V'] = "...-", ['W'] = ".--", ['X'] = "-..-", ['Y'] = "-.--", ['Z'] = "--..", ['0'] = "-----",
        ['1'] = ".----", ['2'] = "..---", ['3'] = "...--", ['4'] = "....-", ['5'] = ".....", ['6'] = "-....",
        ['7'] = "--...", ['8'] = "---..", ['9'] = "----.", ['.'] = ".-.-.-", ['/'] = "-..-.",
    };

    // keyed intervals (s) of `cycles` cycles; message(k): the text of cycle k
    static List<(double t0, double t1)> Keying(int cycles, Func<int, string> message, double u = 0.08)
    {
        var on = new List<(double, double)>();
        double t = 3;
        for (int k = 0; k < cycles; k++)
        {
            for (int copy = 0; copy < 2; copy++)
            {
                foreach (char c in message(k) + "  ")
                {
                    if (c == ' ') { t += 4 * u; continue; }              // 7 units with the letter's 3
                    foreach (char e in Morse[c])
                    {
                        double l = e == '-' ? 3 * u : u;
                        on.Add((t, t + l));
                        t += l + u;
                    }
                    t += 2 * u;
                }
            }
            on.Add((t, t + 32));                                        // the carrier
            t += 32 + 14 * u;
        }
        return on;
    }

    // the audio: the tone keyed (5 ms edges) in white noise, at snr dB in 2500 Hz
    static float[] Audio(List<(double t0, double t1)> on, int fs, double toneHz, double snr, int seed = 1)
    {
        double dur = on[^1].t1 + 5;
        var x = new float[(int)(dur * fs)];
        var rnd = new Random(seed);
        double sigma = 0.05, a = Math.Sqrt(2 * Math.Pow(10, snr / 10) * sigma * sigma * 2500.0 / (fs / 2.0));
        for (int i = 0; i < x.Length; i++)
        {
            double g = Math.Sqrt(-2 * Math.Log(1 - rnd.NextDouble())) * Math.Cos(2 * Math.PI * rnd.NextDouble());
            x[i] = (float)(sigma * g);
        }
        foreach (var (t0, t1) in on)
            for (int i = (int)(t0 * fs); i < (int)(t1 * fs) && i < x.Length; i++)
            {
                double t = (double)i / fs, e = Math.Min(1, Math.Min(t - t0, t1 - t) / 0.005);
                x[i] += (float)(a * 0.5 * (1 - Math.Cos(Math.PI * Math.Max(0, e))) * Math.Sin(2 * Math.PI * toneHz * t));
            }
        return x;
    }

    [Fact]
    public void Library_present_and_labelled()
    {
        Assert.True(LibTwist.HasCw);
        Assert.Equal("CW", LibTwist.ProtoName(TwlProto.Cw));
        var s = CwDecoder.DefaultSettings();
        Assert.Equal(800, s.FCenter);
    }

    // through the binding: pushed in 10 s blocks at 48 kHz and decoded
    // after each, as the application does (the deep decoding wants the same
    // CALL LOC sure twice in a row); the beacon's CALL LOC from 6 cycles at
    // -12 dB, its time that of its last copy
    [Fact]
    public void Decoder_finds_the_beacon()
    {
        const int fs = 48000;
        var on = Keying(6, _ => "F5ZZO JN03XX");
        var x = Audio(on, fs, 800, -12);
        using var d = new CwDecoder();
        var spots = Array.Empty<TwlSpot>();
        var texts = Array.Empty<CwText>();
        var found = new List<TwlSpot>();
        bool textOk = false;
        for (int i = 0; i < x.Length; i += 10 * fs)
        {
            int n = Math.Min(10 * fs, x.Length - i);
            d.Push(x[i..(i + n)], n, fs);
            (spots, texts) = d.Decode(CwDecoder.DefaultSettings());
            if (spots.Length > 0) found.Add(spots[0]);
            textOk |= texts.Any(t => t.Kind == 0 && t.Ok == 1 && t.Text == "F5ZZO JN03XX");
        }
        Assert.InRange(d.Held, x.Length / (double)fs - 0.5, x.Length / (double)fs + 0.5);
        Assert.NotEmpty(found);
        Assert.All(found, f => Assert.Equal("F5ZZO", f.Call));
        var p = found[^1];
        Assert.Equal("F5ZZO", p.Call);
        Assert.Equal("JN03XX", p.Loc);
        Assert.Equal(TwlProto.Cw, p.Proto);
        Assert.InRange(p.Freq, 798, 802);
        Assert.InRange(p.Snr, -17, -13);                // (-12 dB carrier-on: -15 as the frames)
        Assert.True(textOk);
        // the last copy of the last cycle: its start
        Assert.InRange(p.Start, 0, x.Length / (double)fs);
    }

    // an OOK beacon: its CW on its carrier, in the OOK zone (1500 Hz), not
    // in the CW zone (800): found there too; the progress reported
    [Fact]
    public void Receiver_searches_the_ook_zone_too()
    {
        const int fs = 8000;
        var on = Keying(5, _ => "F5ZZO JN03XX");
        var path = Path.Combine(Path.GetTempPath(), $"twist-cw-ook-{Guid.NewGuid():N}.wav");
        Wav.WriteMono16(path, Audio(on, fs, 1500, -6, seed: 3), fs);
        try
        {
            var spots = new List<Spot>();
            var progress = new List<CwProgress>();
            using var rx = new Receiver();
            rx.CwOn = true;                                            // (CW zone 800 +/- 300, OOK zone 1500 +/- 200)
            rx.SpotDecoded += s => { lock (spots) spots.Add(s); };
            rx.CwProgressed += c => { lock (progress) progress.Add(c); };
            rx.StartFile(path, fast: true);
            var until = DateTime.UtcNow.AddMinutes(5);
            while (rx.Running && DateTime.UtcNow < until) Thread.Sleep(50);
            var s1 = Assert.Single(spots, s => s.Proto == TwlProto.Cw);
            Assert.Equal("F5ZZO", s1.Call);
            Assert.InRange(s1.FreqHz, 1495, 1505);
            Assert.Contains(progress, c => c.Reading == "" && c.HeldSeconds > 0);
            Assert.Contains(progress, c => c.Reading == "F5ZZO JN03XX" && c.Sure);
        }
        finally { File.Delete(path); }
    }

    // nothing without a CW: the carriers alone
    [Fact]
    public void Decoder_nothing_without_cw()
    {
        const int fs = 8000;
        var on = Keying(6, _ => "F5ZZO JN03XX").Where(k => k.t1 - k.t0 > 10).ToList();
        var x = Audio(on, fs, 800, -12, seed: 2);
        using var d = new CwDecoder();
        d.Push(x, x.Length, fs);
        var (spots, _) = d.Decode(CwDecoder.DefaultSettings());
        Assert.Empty(spots);
    }

    // through the receiver, a file replayed: one CW spot (not one per
    // decode), the telemetry of each cycle in the texts
    [Fact]
    public void Receiver_reports_the_beacon_once_and_its_telemetry()
    {
        const int fs = 12000;
        string[] volts = ["12.4V", "11.7V", "11.0V", "10.3V", "9.6V", "8.9V", "8.2V"];
        var on = Keying(7, k => "F5ZZO JN03XX " + volts[k]);
        var path = Path.Combine(Path.GetTempPath(), $"twist-cw-{Guid.NewGuid():N}.wav");
        Wav.WriteMono16(path, Audio(on, fs, 800, -8), fs);
        try
        {
            var spots = new List<Spot>();
            var tel = new List<string>();
            using var rx = new Receiver();
            Assert.False(rx.CwOn);                                    // not by default
            rx.CwOn = true;
            rx.SpotDecoded += s => { lock (spots) spots.Add(s); };
            rx.CwDecoded += l => { lock (tel) tel.AddRange(l.Where(t => t.text.Kind == 1).Select(t => t.text.Text)); };
            rx.StartFile(path, fast: true);
            var until = DateTime.UtcNow.AddMinutes(5);
            while (rx.Running && DateTime.UtcNow < until) Thread.Sleep(50);
            var cw = spots.Where(s => s.Proto == TwlProto.Cw).ToList();
            var s1 = Assert.Single(cw);
            Assert.Equal("F5ZZO", s1.Call);
            Assert.Equal("JN03XX", s1.Loc);
            Assert.DoesNotContain(spots, s => s.Proto != TwlProto.Cw);  // (no frame in this file)
            // the telemetry: each value once at most, never a wrong one
            Assert.Equal(tel.Count, tel.Distinct().Count());
            Assert.All(tel, t => Assert.Contains(t, volts));
            Assert.True(tel.Count >= 4, string.Join(", ", tel));
        }
        finally { File.Delete(path); }
    }
}
