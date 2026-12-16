# gmsv_pcmstream

Copy the binary for your server from `bin/` to `garrysmod/lua/bin/`, and `example/pcmstream_example.lua` to `garrysmod/lua/autorun/server/`.

| Server | File |
| --- | --- |
| Windows 32-bit | gmsv_pcmstream_win32.dll |
| Windows 64-bit | gmsv_pcmstream_win64.dll |
| Linux 32-bit | gmsv_pcmstream_linux.dll |
| Linux 64-bit | gmsv_pcmstream_linux64.dll |

The console prints `[pcmstream] voice hook installed` once the first human player connects.

## Hook

`PCMStream(ply, pcm, sampleRate)` runs for each decoded voice packet after the configured effects have been applied to a separate PCM copy.

- `pcm`: signed 16-bit little-endian mono, 24000 Hz, with effects applied
- return `false` to block the original voice packet
- return a string in the same format to provide replacement PCM when voice effects are explicitly enabled
- return nothing to leave the original voice packet alone

Effects are sent to `PCMStream` only by default. Normal in-game voice is not modified unless you call `pcmstream.SetVoiceEffects(ply, true)`. Call `pcmstream.SetVoiceEffects(ply, false)` to restore the default behavior.

## Effects

`pcmstream.SetEffect(ply, name, value)` returns true on success. Effects stack. A value of 0 turns one off.

| Name | Value |
| --- | --- |
| pitch | ratio, 0.5 to 2 |
| desample | hold every N samples, 2 or more |
| bitcrush | quantisation step, e.g. 350 |
| robot | modulation frequency in Hz, e.g. 60 |
| lowpass / highpass | cutoff in Hz |
| echo | delay in seconds, under 1 |
| gain | volume multiplier |

`pcmstream.SetVoiceEffects(ply, enabled)` opts that player into applying effects to normal in-game voice as well. It is disabled by default.

`pcmstream.ClearEffects(ply)` removes them all. `pcmstream.IsHooked()` tells you if the voice hook is active.

## Notes

- Needs Steam voice (the default, `sv_use_steam_voice 1`).
- No signature scanning. It relies on the engine's interface and vtable layout, so it only needs a rebuild if those change.

## Building

    pip install ziglang
    git clone -b v1.5.2 https://github.com/xiph/opus
    ./build.sh
