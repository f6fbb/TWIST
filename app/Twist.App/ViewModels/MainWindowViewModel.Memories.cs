using System.Collections.ObjectModel;
using Avalonia.Threading;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Twist.App.Services;
using Twist.App.Lang;

namespace Twist.App.ViewModels;

// a station of the profile: its name and the radio's dial frequency
public sealed record MemoryItem(string Name, double MHz)
{
    public string Display => Name == "" ? MainWindowViewModel.FormatMHz(MHz) : $"{Name} · {MainWindowViewModel.FormatMHz(MHz)}";
}

// The memories of the profile, in the title bar: one chosen tunes the
// radio (CAT) - or, without CAT, sets the frequency of the spots (the
// radio then tuned by hand). Added and changed there too, in two small
// panels (+ and ✎): no trip to the settings.
public partial class MainWindowViewModel
{
    public ObservableCollection<MemoryItem> Memories { get; } = new();
    [ObservableProperty] private MemoryItem? _selectedMemory;
    [ObservableProperty] private string _memName = "";
    [ObservableProperty] private string _memFreq = "";
    public bool HasMemories => Memories.Count > 0;
    public bool MemorySelected => SelectedMemory is not null;

    void LoadMemories()
    {
        bool was = _loading; _loading = true;
        Memories.Clear();
        foreach (var m in _cfg.Current.Memories) Memories.Add(new MemoryItem(m.Name, m.FrequencyMHz));
        SelectedMemory = Matching();
        _loading = was;
        OnPropertyChanged(nameof(HasMemories));
    }

    // the memory at the radio's frequency now (1 Hz), if any
    MemoryItem? Matching() =>
        Num(RadioFrequency) is double mhz ? Memories.FirstOrDefault(m => Math.Abs(m.MHz - mhz) < 1e-6) : null;

    void SyncMemorySelection()
    {
        var m = Matching();
        if (m == SelectedMemory) return;
        bool was = _loading; _loading = true; SelectedMemory = m; _loading = was;
    }

    partial void OnSelectedMemoryChanged(MemoryItem? value)
    {
        OnPropertyChanged(nameof(MemorySelected));
        if (_loading || value is null) return;
        Tune(value);
    }

    // to the memory's frequency: CAT if the radio answers, else the
    // frequency typed (the radio tuned by hand)
    void Tune(MemoryItem m)
    {
        if (_beacon?.Active == true || CycleRunning || _rig?.PttOn == true)
        {
            Log(L.T("mémoire non appliquée : émission ou cycle en cours"), warning: true);
            Dispatcher.UIThread.Post(SyncMemorySelection);
            return;
        }
        var rig = _rig;
        if (rig is { Connected: true })
        {
            Task.Run(() =>
            {
                var err = rig.SetFrequency(m.MHz * 1e6);
                Dispatcher.UIThread.Post(() =>
                {
                    if (err is null)
                    {
                        RadioFrequency = FormatMHz(m.MHz);
                        Log(L.F("mémoire « {0} » : radio sur {1} MHz", m.Name, FormatMHz(m.MHz)));
                    }
                    else
                    {
                        Log(L.F("mémoire « {0} » : {1}", m.Name, err), warning: true);
                        SyncMemorySelection();
                    }
                });
            });
            return;
        }
        if (FreqFromCat && _rig is not null)
        {
            Log(L.F("mémoire « {0} » : la radio ne répond pas (CAT)", m.Name), warning: true);
            Dispatcher.UIThread.Post(SyncMemorySelection);
            return;
        }
        RadioFrequency = FormatMHz(m.MHz);
        Log(L.F("mémoire « {0} » : {1} MHz — sans CAT, régler la radio à la main", m.Name, FormatMHz(m.MHz)));
    }

    // ---- the + panel: a new memory, from the frequency now ----

    [RelayCommand]
    void PrepareMemoryAdd()
    {
        MemFreq = RadioFrequency;
        // a name to start from: the last callsign received (the station heard)
        MemName = Spots.Count > 0 ? (Spots[0].Call ?? "").Trim().ToUpperInvariant() : "";
    }

    [RelayCommand]
    void AddMemory()
    {
        if (ParseMHz(MemFreq) is not double mhz) { Log(L.F("mémoire : fréquence « {0} » illisible", MemFreq), warning: true); return; }
        var list = _cfg.Current.Memories;
        var name = MemName.Trim();
        var same = list.FindIndex(x => Math.Abs(x.FrequencyMHz - mhz) < 1e-6);
        if (same >= 0) list[same].Name = name;                    // (the same frequency: renamed)
        else list.Add(new MemorySettings { Name = name, FrequencyMHz = mhz });
        SaveMemories();
        Log(L.F("mémoire « {0} » {1} MHz ajoutée", name, FormatMHz(mhz)));
    }

    // ---- the ✎ panel: the memory chosen ----

    [RelayCommand]
    void PrepareMemoryEdit()
    {
        if (SelectedMemory is not MemoryItem m) return;
        MemName = m.Name; MemFreq = FormatMHz(m.MHz);
    }

    int SelectedIndex() =>
        SelectedMemory is MemoryItem m ? _cfg.Current.Memories.FindIndex(x => x.Name == m.Name && Math.Abs(x.FrequencyMHz - m.MHz) < 1e-6) : -1;

    [RelayCommand]
    void SaveMemory()
    {
        int i = SelectedIndex();
        if (i < 0) return;
        if (ParseMHz(MemFreq) is not double mhz) { Log(L.F("mémoire : fréquence « {0} » illisible", MemFreq), warning: true); return; }
        var x = _cfg.Current.Memories[i];
        x.Name = MemName.Trim(); x.FrequencyMHz = mhz;
        SaveMemories();
    }

    [RelayCommand]
    void MemoryFromRadio() => MemFreq = RadioFrequency;

    [RelayCommand]
    void DeleteMemory()
    {
        int i = SelectedIndex();
        if (i < 0) return;
        var x = _cfg.Current.Memories[i];
        _cfg.Current.Memories.RemoveAt(i);
        SaveMemories();
        Log(L.F("mémoire « {0} » supprimée", x.Name));
    }

    [RelayCommand]
    void MoveMemory(string dir)
    {
        int i = SelectedIndex(), j = i + (dir == "up" ? -1 : 1);
        var list = _cfg.Current.Memories;
        if (i < 0 || j < 0 || j >= list.Count) return;
        (list[i], list[j]) = (list[j], list[i]);
        SaveMemories();
    }

    void SaveMemories()
    {
        LoadMemories();
        Touch();
        _saveTimer.Stop(); _saveTimer.Start();
    }

    // "144,489 000", "144.489", "144489000" (Hz) -> MHz
    static double? ParseMHz(string t)
    {
        var v = Num((t ?? "").Replace(" ", "").Replace(" ", ""));
        if (v is not double x || x <= 0) return null;
        if (x > 1e5) x /= 1e6;                                     // typed in Hz
        return x is > 0.01 and < 300000 ? Math.Round(x, 6) : null;
    }

    // ---- the RF frequency of a spot: the radio's at the end of its frame ----

    // the changes of the radio's frequency (time, before), newest last
    readonly List<(DateTime utc, double before)> _freqChanges = new();

    void FreqChanged(double before)
    {
        _freqChanges.Add((DateTime.UtcNow, before));
        if (_freqChanges.Count > 64) _freqChanges.RemoveAt(0);
    }

    // the radio's frequency at a moment: the current one, unless it was
    // changed since (then the one before each change, back to that moment)
    double FreqAt(DateTime utc) => FreqAt(Num(RadioFrequency) ?? 0, _freqChanges, utc);

    public static double FreqAt(double now, IReadOnlyList<(DateTime utc, double before)> changes, DateTime utc)
    {
        double mhz = now;
        for (int i = changes.Count - 1; i >= 0 && changes[i].utc > utc; i--) mhz = changes[i].before;
        return mhz;
    }

    // a frame is the radio's frequency at its end: decoded after a change,
    // it is still the frequency it was heard on; a frequency set a little
    // late (radio tuned by hand, then the memory or the field) is that of
    // the frame if set before its end. The list, the spots (fbbspots, MQTT)
    // and the journal: the same value.
    double? RfMHz(DateTime startUtc, double audioHz, double frameS = 0)
    {
        double mhz = FreqAt(startUtc.AddSeconds(frameS));
        return mhz > 0 ? mhz + audioHz / 1e6 : null;
    }
}
