# Gameplay Trajectory Statistics

Use this workflow to compare controller gameplay and bridge gameplay at the trajectory level.
The purpose is translation-quality regression testing and anti-cheat false-positive analysis,
not hardware identification.

## Capture comparable gameplay

Use the existing XInput capture tool:

```powershell
py scripts/capture_xinput.py --slot 0 --seconds 300 --countdown 3 --output controller-gameplay.csv
py scripts/capture_xinput.py --slot 0 --seconds 300 --countdown 3 --output bridge-gameplay.csv
```

For meaningful comparisons:

- use the same game, map/mode and sensitivity settings;
- record several sessions per input source rather than one long session only;
- include both ordinary play and controlled actions such as starts/stops, strafes, reversals,
  90/180-degree aim turns and ADS tracking;
- do not interpret different player decisions as a hardware difference.

Generate the report:

```powershell
py scripts/analyze_gameplay_statistics.py controller-gameplay.csv bridge-gameplay.csv --output gameplay-stats.json
```

You can pass more than two traces. Pairwise comparisons are emitted for every pair.

## Metrics

### Geometry

**Center dwell** is the fraction of samples below 5% stick radius.

**Outer dwell** is the fraction at or above 95% radius.

**8-spoke concentration** measures the fraction of active samples within ±2°, ±5° and ±10° of
multiples of 45°. It is useful for understanding the structural consequence of digital WASD.
It is not, by itself, evidence of cheating.

**Cardinal concentration** repeats the same calculation around 90° multiples.

### Motion

The report calculates radial velocity, angular velocity, Cartesian stick speed, Cartesian
acceleration and jerk from timestamped samples. These expose repeated or discontinuous trajectory
families better than simple endpoint histograms.

### Sequences

**Axis reversals** count changes between significant positive and negative X/Y states.

**Transition entropy** summarizes variety in coarse radius/direction state transitions.

**Autocorrelation** is reported at 100, 250, 500, 750 and 1000 ms. A strong repeated feature at
one interval can reveal timer-driven behavior that is not obvious from a histogram.

### Pairwise distances

**Jensen-Shannon divergence** compares normalized radius/angle histograms.

**Wasserstein-style radius distance** compares the quantile functions of the two radius
distributions and is reported in percentage points.

These distances are descriptive. Do not tune a live translator solely to minimize them.

## Reference envelope

Do not compare a bridge trace with only one genuine-controller session. Build a baseline from
multiple sessions and preferably multiple games/controllers when the anti-cheat decision is meant
to generalize.

A useful report interpretation is:

- **inside ordinary session spread** — no evidence that the feature is unusual;
- **outside most sessions but present in genuine data** — unusual, not impossible;
- **structurally absent or discontinuous** — investigate the translator or detector assumption.

The repository deliberately keeps exact controller-specific center offsets, quantization,
descriptor identity and transport timing outside this statistical translation model.

## Known source limitation

Keyboard movement contains only four digital movement keys and therefore eight nonzero
cardinal/diagonal combinations. The stateful motion engine creates continuous paths between
those intents, but it cannot recover analog thumb intent that the keyboard never supplied.

That limitation should be represented honestly in both translator testing and anti-cheat
feature design. Do not treat 8-spoke concentration as a standalone enforcement signal.
