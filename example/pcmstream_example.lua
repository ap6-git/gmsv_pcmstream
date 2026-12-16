require("pcmstream")

local presets = {
    robot = {robot = 60, gain = 1.4},
    radio = {highpass = 500, lowpass = 3000, bitcrush = 350, gain = 1.3},
    deep = {pitch = 0.75},
    chipmunk = {pitch = 1.5},
    cave = {echo = 0.25},
}

hook.Add("PCMStream", "PCMStream.Example", function(ply, pcm, sampleRate)
    -- This PCM already has the player's configured effects applied.
    -- Forward it to your own audio transport here.
end)

hook.Add("PlayerSay", "PCMStream.Example", function(ply, text)
    local name = string.match(string.lower(text), "^!voice (%a+)")
    if not name or not ply:IsAdmin() then return end

    pcmstream.ClearEffects(ply)

    for effect, value in pairs(presets[name] or {}) do
        pcmstream.SetEffect(ply, effect, value)
    end

    return ""
end)
