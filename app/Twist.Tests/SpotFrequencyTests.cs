using Twist.App.ViewModels;
using Xunit;

namespace Twist.Tests;

// The RF frequency of a spot: the radio's at the end of its frame
public class SpotFrequencyTests
{
    static readonly DateTime T0 = new(2026, 12, 29, 6, 48, 58, DateTimeKind.Utc);

    [Fact]
    public void No_change_the_current_frequency()
        => Assert.Equal(144.4746, MainWindowViewModel.FreqAt(144.4746, [], T0));

    [Fact]
    public void Set_a_little_late_during_the_frame_the_new_one()
    {
        // radio tuned by hand to F5ZAL, the memory chosen 20 s into a 60 s frame
        var changes = new List<(DateTime, double)> { (T0.AddSeconds(20), 144.4891) };
        Assert.Equal(144.4746, MainWindowViewModel.FreqAt(144.4746, changes, T0.AddSeconds(60)));
    }

    [Fact]
    public void Changed_after_the_frame_the_one_before()
        => Assert.Equal(144.4865, MainWindowViewModel.FreqAt(144.4746, [(T0.AddSeconds(90), 144.4865)], T0.AddSeconds(60)));

    [Fact]
    public void Several_changes_since_the_one_in_force_then()
    {
        var changes = new List<(DateTime, double)>
        {
            (T0.AddSeconds(-30), 144.4000),   // before the frame
            (T0.AddSeconds(70), 144.4865),    // 144.4865 → 144.4891
            (T0.AddSeconds(80), 144.4891),    // 144.4891 → now 144.4746
        };
        Assert.Equal(144.4865, MainWindowViewModel.FreqAt(144.4746, changes, T0.AddSeconds(60)));
        Assert.Equal(144.4891, MainWindowViewModel.FreqAt(144.4746, changes, T0.AddSeconds(75)));
        Assert.Equal(144.4746, MainWindowViewModel.FreqAt(144.4746, changes, T0.AddSeconds(85)));
    }
}
