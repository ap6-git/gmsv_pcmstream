# gmsv_pcmstream

A serverside Garry's Mod binary module that hands player voice chat to Lua as raw PCM audio.
Your server's players do not need to install this binary for it to work, it only needs to be installed on your **dedicated server**.

With it you can:

- receive every player's voice as PCM in a `PCMStream` hook
- block a player's voice from Lua
- apply built-in effects (pitch, robot, echo, filters and more)
- choose whether those effects, or your own replacement audio, are heard in normal in-game voice

Windows and Linux servers are supported, both 32-bit and 64-bit.

## Installation

You **do not need to build anything from source**. Compiled binaries are available from the repository's tags.

### 1. Check your server's OS and architecture

Run this in your **server** console:

    lua_run print(jit.os, jit.arch)

Pick the binary that matches the output. What matters is the server's platform, not your own PC's.

| `jit.os` | `jit.arch` | Binary |
| --- | --- | --- |
| Windows | x86 | `gmsv_pcmstream_win32.dll` |
| Windows | x64 | `gmsv_pcmstream_win64.dll` |
| Linux | x86 | `gmsv_pcmstream_linux.dll` |
| Linux | x64 | `gmsv_pcmstream_linux64.dll` |

The Linux files really do end in `.dll`. This is Garry's Mod's naming convention, so don't rename them.

### 2. Download it

1. Open the [tags page](https://github.com/ap6-git/gmsv_pcmstream/tags) and pick the newest tag.
2. Download that tag's zip or tar.gz archive.
3. Take the binary you need from the `bin/` folder.

### 3. Install it

Copy the binary into `garrysmod/lua/bin/` on **your server**. Create the `bin` folder if it doesn't exist.

Then load the module from a serverside Lua file, such as one in `garrysmod/lua/autorun/server/`:

```lua
require("pcmstream")
```

To try it out, copy `example/pcmstream_example.lua` into `garrysmod/lua/autorun/server/`. It lets admins type `!voice robot`, `radio`, `deep`, `chipmunk` or `cave` in chat to change their own voice for the `PCMStream` hook. To hear it in game, you also need [`pcmstream.SetVoiceEffects`](#pcmstreamsetvoiceeffectsply-enabled).

### 4. Check that it works

Restart the server. The console should print:

    [pcmstream] loaded, waiting for a player to join

Once the first human player connects, it should print:

    [pcmstream] voice hook installed

The server must use Steam voice, which is the default (`sv_use_steam_voice 1`).

## Lua API

Everything below is serverside only, and is available after `require("pcmstream")`.

| Name | Type | Purpose |
| --- | --- | --- |
| [`PCMStream`](#pcmstream-hook) | hook | Receive, block or replace voice audio |
| [`pcmstream.SetEffect`](#pcmstreamseteffectply-name-value) | function | Set or turn off one effect on a player |
| [`pcmstream.ClearEffects`](#pcmstreamcleareffectsply) | function | Turn off all of a player's effects |
| [`pcmstream.SetVoiceEffects`](#pcmstreamsetvoiceeffectsply-enabled) | function | Choose whether changes are heard in game |
| [`pcmstream.IsHooked`](#pcmstreamishooked) | function | Check whether the voice hook is active |

### `PCMStream` hook

```lua
hook.Add("PCMStream", "MyAddon", function(ply, pcm, sampleRate)
end)
```

Runs for each voice packet the server receives and decodes. It runs before the engine relays the packet, so it also receives speech that no other player ends up hearing.

| Argument | Type | Description |
| --- | --- | --- |
| `ply` | Player | The player who is speaking |
| `pcm` | string | Binary audio data, with the player's effects already applied |
| `sampleRate` | number | Always `24000` |

`pcm` is signed 16-bit little-endian mono audio, so each sample is 2 bytes and `#pcm / 2` is the number of samples. The length varies between packets, up to 2 seconds (96000 bytes).

There is no separate event for when a player stops talking. If you need one, treat a short gap between hook calls as the end of speech.

#### Return values

| Return | Result |
| --- | --- |
| nothing | The packet carries on normally. If voice effects are enabled for the player, their effects are heard in game, otherwise the original voice is. |
| `false` | The packet is blocked and nobody hears it. This works even if voice effects are disabled. |
| a string | Replaces the audio, in the same PCM format. This is **only heard if voice effects are enabled** for the player, otherwise it is ignored. |

As with any GMod hook, once one `PCMStream` hook returns a value, the remaining ones are not run.

Notes on replacement audio:

- Keep it the same length as `pcm` where possible.
- Audio is encoded in 20 ms frames (960 bytes). A partial frame is held until the next packet.
- Anything over 96000 bytes is cut off. Replacements much longer than the input may also lose audio when the player stops talking.
- To silence a packet, return `false` rather than an empty string.

The hook runs on the server's main thread for every voice packet, so keep it fast.

### `pcmstream.SetEffect(ply, name, value)`

Sets one effect on a player.

| Argument | Type | Description |
| --- | --- | --- |
| `ply` | Player | The player to change |
| `name` | string | An effect name from the table below (case-sensitive) |
| `value` | number | The effect's setting. `0` turns it off. |

**Returns** `true` on success. Returns `false` if the player is invalid, the effect name is unknown or `name` is not a string. An invalid player or unknown name also prints a console message.

| Name | Value | Example |
| --- | --- | --- |
| `pitch` | Pitch ratio, clamped to 0.5 - 2. Below 1 is deeper, above 1 is higher. | `0.75` |
| `desample` | Holds each sample for this many samples. Whole numbers of 2 or more. | `4` |
| `bitcrush` | Quantisation step. Larger is harsher. | `350` |
| `robot` | Modulation frequency in Hz | `60` |
| `lowpass` | Cutoff in Hz, clamped to 10 - 11000. Removes frequencies above it. | `3000` |
| `highpass` | Cutoff in Hz, clamped to 10 - 11000. Removes frequencies below it. | `500` |
| `echo` | Delay in seconds, up to just under 1 | `0.25` |
| `gain` | Volume multiplier. Loud audio is clipped. | `1.4` |

- Effects stack. They are always applied in the order listed above, whatever order you set them in.
- Setting an effect again replaces its value.
- A missing, negative or non-number value (including a string such as `"60"`), or one above 100000, also turns the effect off.
- To turn off `pitch` or `gain`, use `0` rather than `1`, which leaves the effect active.
- An echo only plays while voice packets are arriving, so its tail can carry over into the next time the player speaks.

```lua
pcmstream.SetEffect(ply, "highpass", 500)
pcmstream.SetEffect(ply, "lowpass", 3000)
pcmstream.SetEffect(ply, "bitcrush", 350)

pcmstream.SetEffect(ply, "bitcrush", 0)
```

By default, effects only change the audio given to the `PCMStream` hook. Normal in-game voice is not modified.

### `pcmstream.ClearEffects(ply)`

Turns off all of a player's effects. It returns nothing, and does not change their `SetVoiceEffects` setting.

```lua
pcmstream.ClearEffects(ply)
```

### `pcmstream.SetVoiceEffects(ply, enabled)`

Controls whether a player's effects, and any replacement audio returned by the hook, are heard in normal in-game voice. Disabled by default.

| Argument | Type | Description |
| --- | --- | --- |
| `ply` | Player | The player to change |
| `enabled` | boolean | `true` to enable, `false` to disable |

**Returns** `true` on success, or `false` if the player is invalid or an argument is missing.

Pass a real boolean. As in all Lua, `0` counts as true.

```lua
pcmstream.SetEffect(ply, "pitch", 1.5)
pcmstream.SetVoiceEffects(ply, true)
```

### `pcmstream.IsHooked()`

**Returns** `true` if the voice hook is installed. This is `false` until the first human player has connected.

```lua
print(pcmstream.IsHooked())
```

### How long settings last

Effects and the `SetVoiceEffects` setting are cleared when a player reconnects and when the map changes. To keep them, store them yourself and apply them again, for example in `PlayerInitialSpawn`.

## Examples

### Block voice

```lua
hook.Add("PCMStream", "MyAddon.Block", function(ply)
    if ply:GetNWBool("voiceBlocked") then return false end
end)
```

### Measure loudness

```lua
hook.Add("PCMStream", "MyAddon.Loudness", function(ply, pcm, sampleRate)
    local total = 0

    for i = 1, #pcm, 2 do
        local low, high = string.byte(pcm, i, i + 1)
        local sample = low + high * 256
        if sample >= 32768 then sample = sample - 65536 end
        total = total + sample * sample
    end

    local loudness = math.sqrt(total / (#pcm / 2))
    print(ply:Nick(), math.floor(loudness), #pcm / 2 / sampleRate)
end)
```

This prints the player's name, the packet's average (RMS) loudness from 0 to 32768 and its length in seconds.

### Replace audio

This halves a player's volume:

```lua
hook.Add("PCMStream", "MyAddon.Quieter", function(ply, pcm)
    local out = {}

    for i = 1, #pcm, 2 do
        local low, high = string.byte(pcm, i, i + 1)
        local sample = low + high * 256
        if sample >= 32768 then sample = sample - 65536 end
        sample = math.floor(sample * 0.5) % 65536
        out[#out + 1] = string.char(sample % 256, math.floor(sample / 256))
    end

    return table.concat(out)
end)

hook.Add("PlayerInitialSpawn", "MyAddon.Quieter", function(ply)
    pcmstream.SetVoiceEffects(ply, true)
end)
```

## Troubleshooting

| Problem | What to check |
| --- | --- |
| `require("pcmstream")` errors | The binary is in `garrysmod/lua/bin/`, matches `jit.os` and `jit.arch`, and has its original name. |
| `pcmstream` is `nil` after `require` | Look for a `[pcmstream]` message in the console saying what could not be found. |
| `engine layout not recognised` | The game's internals don't match what the module expects. A game update may require a new version. |
| Hook installed, but `PCMStream` never runs | `sv_use_steam_voice` is `1` and a human player is speaking. |
| Effects can't be heard in game | Call `pcmstream.SetVoiceEffects(ply, true)` for that player. |

The module does no signature scanning. It relies on the engine's interface and vtable layout, so most game updates should not require a new binary.

## Building from source

This is only needed if you want to change the module. You need Git, Python 3 and a POSIX shell (Linux, macOS, WSL or similar).

```sh
git clone https://github.com/ap6-git/gmsv_pcmstream
cd gmsv_pcmstream
git clone -b v1.5.2 https://github.com/xiph/opus

python3 -m venv .venv
. .venv/bin/activate
pip install ziglang

./build.sh
```

`build.sh` cross-compiles all four binaries into `bin/`. To use an Opus checkout in another location, set `OPUS_DIR` to its path.

Opus is statically linked into the binaries. Its license is in [`LICENSE-opus.txt`](LICENSE-opus.txt).
