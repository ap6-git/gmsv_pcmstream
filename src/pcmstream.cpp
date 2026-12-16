#include "platform.h"
#include "voice.h"
#include "effects.h"

#include <cstdio>
#include <vector>

struct lua_State;
typedef int (*lua_CFunction)(lua_State *);

namespace {

const int globalsIndex = -10002;
const int typeBoolean = 1;
const int typeNumber = 3;
const int typeString = 4;
const int typeTable = 5;
const int typeUserdata = 7;
// GMod numbers its own userdata types (Entity, Vector, ...) from 9 up
const int typeCustom = 9;
const int maxPlayers = 128;

// Vtable indices from the Source SDK 2013 interfaces GMod uses
const int getPlayerNetInfoIndex = 20;
#ifdef _WIN32
const int getMsgHandlerIndex = 49;
const int processVoiceIndex = 7;
const int getNameIndex = 9;
#else
const int getMsgHandlerIndex = 50;
const int processVoiceIndex = 8;
const int getNameIndex = 10;
#endif

void (*lua_getfield)(lua_State *, int, const char *);
void (*lua_setfield)(lua_State *, int, const char *);
void (*lua_createtable)(lua_State *, int, int);
void (*lua_pushlstring)(lua_State *, const char *, size_t);
void (*lua_pushnumber)(lua_State *, double);
void (*lua_pushboolean)(lua_State *, int);
void (*lua_pushvalue)(lua_State *, int);
void (*lua_pushcclosure)(lua_State *, lua_CFunction, int);
int (*lua_pcall)(lua_State *, int, int, int);
void (*lua_settop)(lua_State *, int);
int (*lua_gettop)(lua_State *);
int (*lua_type)(lua_State *, int);
const char *(*lua_tolstring)(lua_State *, int, size_t *);
double (*lua_tonumber)(lua_State *, int);
int (*lua_toboolean)(lua_State *, int);

struct BitReader {
    const uint8_t *data;
    int dataBytes;
    int dataBits;
    int currentBit;
    bool overflow;
    bool assertOnOverflow;
    const char *debugName;
};

struct VoiceMessage {
    void *vtable;
    bool reliable;
    void *netChannel;
    void *handler;
    int length;
    BitReader in;
};

struct Player {
    int userID = -1;
    bool effectsToVoice = false;
    voice::Codec codec;
    effects::Chain chain;
};

typedef bool (MEMBERCALL *ProcessVoiceFn)(void *, VoiceMessage *);

lua_State *state = nullptr;
platform::Module engine;
void *engineServer = nullptr;
void **hookedSlot = nullptr;
ProcessVoiceFn original = nullptr;
bool warned = false;
Player players[maxPlayers + 1];

// Goes through tier0 so it works even when the Lua functions could not be loaded
void report(const char *text, const char *detail = "") {
    platform::Module tier0 = platform::find(
#ifdef _WIN32
        "tier0"
#else
        "libtier0"
#endif
    );

    void (*message)(const char *, ...) = nullptr;
    if (tier0.handle) message = reinterpret_cast<void (*)(const char *, ...)>(platform::symbol(tier0, "Msg"));

    if (message) message("[pcmstream] %s%s\n", text, detail);
    else std::printf("[pcmstream] %s%s\n", text, detail);
}

template <typename Fn>
Fn virtualFunction(void *object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void ***>(object))[index]);
}

// The IClientMessageHandler of a connected human, or null
void *clientHandler(int index) {
    typedef void *(MEMBERCALL *GetNetInfoFn)(void *, int);
    typedef void *(MEMBERCALL *GetHandlerFn)(void *);

    void *channel = virtualFunction<GetNetInfoFn>(engineServer, getPlayerNetInfoIndex)(engineServer, index);
    if (!channel || !platform::contains(engine, *static_cast<void **>(channel))) return nullptr;

    void *handler = virtualFunction<GetHandlerFn>(channel, getMsgHandlerIndex)(channel);
    // GetMsgHandler returns the IClient base, IClientMessageHandler is the next base of CBaseClient
    return handler ? static_cast<char *>(handler) + sizeof(void *) : nullptr;
}

void pushString(lua_State *L, const char *value) {
    lua_pushlstring(L, value, std::strlen(value));
}

bool call(lua_State *L, int arguments, int results) {
    if (lua_pcall(L, arguments, results, 0) == 0) return true;

    lua_getfield(L, globalsIndex, "ErrorNoHalt");
    lua_pushvalue(L, -2);
    pushString(L, "\n");
    lua_pcall(L, 2, 0, 0);
    return false;
}

int callMethod(lua_State *L, int object, const char *method) {
    int top = lua_gettop(L);
    int result = -1;
    lua_getfield(L, object, method);
    lua_pushvalue(L, object);
    if (call(L, 1, 1) && lua_type(L, -1) == typeNumber) result = (int)lua_tonumber(L, -1);
    lua_settop(L, top);
    return result;
}

Player &playerAt(int index, int userID) {
    Player &player = players[index];
    if (player.userID != userID) {
        player.userID = userID;
        player.effectsToVoice = false;
        player.codec.release();
        player.chain.reset();
    }
    return player;
}

// Returns false if the hook asked for the voice to be blocked
bool runHook(lua_State *L, int entity, std::vector<int16_t> &pcm, bool &modified) {
    if (pcm.empty()) return true;

    lua_getfield(L, globalsIndex, "hook");
    lua_getfield(L, -1, "Run");
    pushString(L, "PCMStream");
    lua_pushvalue(L, entity);
    lua_pushlstring(L, reinterpret_cast<const char *>(pcm.data()), pcm.size() * 2);
    lua_pushnumber(L, voice::sampleRate);
    if (!call(L, 4, 1)) return true;

    if (lua_type(L, -1) == typeString) {
        size_t size = 0;
        const char *data = lua_tolstring(L, -1, &size);
        size_t samples = std::min<size_t>(size / 2, voice::maxSamples);
        pcm.resize(samples);
        if (samples) std::memcpy(pcm.data(), data, samples * 2);
        modified = true;
        return true;
    }

    return lua_type(L, -1) != typeBoolean || lua_toboolean(L, -1) != 0;
}

bool isVoiceMessage(void *self, VoiceMessage *message) {
    typedef const char *(MEMBERCALL *GetNameFn)(void *);

    if (!message || message->handler != self) return false;
    if (std::strcmp(virtualFunction<GetNameFn>(message, getNameIndex)(message), "clc_VoiceData") != 0) return false;

    const BitReader &in = message->in;
    return in.data && message->length >= 96 && message->length % 8 == 0 && message->length <= voice::maxPacket * 8
        && in.currentBit >= 0 && in.currentBit + message->length <= in.dataBits;
}

bool HOOKCALL hookProcessVoice(HOOK_SELF, VoiceMessage *message) {
    if (!isVoiceMessage(self, message)) return original(self, message);

    int index = 0;
    for (int i = 1; i <= maxPlayers && !index; i++) {
        if (clientHandler(i) == self) index = i;
    }
    if (!index) return original(self, message);

    int length = message->length / 8;
    std::vector<uint8_t> packet(length);
    for (int i = 0; i < length; i++) {
        int bit = message->in.currentBit + i * 8;
        int shift = bit & 7;
        int value = message->in.data[bit >> 3] >> shift;
        if (shift) value |= message->in.data[(bit >> 3) + 1] << (8 - shift);
        packet[i] = (uint8_t)value;
    }

    lua_State *L = state;
    int top = lua_gettop(L);

    lua_getfield(L, globalsIndex, "Entity");
    lua_pushnumber(L, index);
    int userID = call(L, 1, 1) ? callMethod(L, top + 1, "UserID") : -1;

    std::vector<int16_t> pcm;
    bool ended = false;
    bool decoded = userID >= 0 && playerAt(index, userID).codec.decode(packet.data(), length, pcm, ended);
    lua_settop(L, top);

    if (!decoded) return original(self, message);

    Player &slot = players[index];

    // Effects are applied to a separate PCM copy for the Lua PCMStream hook.
    // Normal in-game voice remains untouched unless explicitly opted in.
    std::vector<int16_t> effectedPCM = pcm;
    bool modified = false;

    if (slot.chain.active()) {
        slot.chain.process(effectedPCM);
        modified = true;
    }

    lua_getfield(L, globalsIndex, "Entity");
    lua_pushnumber(L, index);
    if (!call(L, 1, 1)) {
        lua_settop(L, top);
        return original(self, message);
    }

    int entity = lua_gettop(L);
    bool allow = runHook(L, entity, effectedPCM, modified);
    lua_settop(L, top);

    if (!allow) return true;
    if (!slot.effectsToVoice || !modified) {
        slot.codec.pending.clear();
        return original(self, message);
    }

    pcm.swap(effectedPCM);

    alignas(4) uint8_t output[voice::maxPacket + 4] = {};
    int size = slot.codec.encode(packet.data(), pcm, ended, output);
    if (size == 0) return true;

    int oldLength = message->length;
    BitReader oldIn = message->in;

    message->length = size * 8;
    message->in.data = output;
    message->in.dataBytes = (size + 3) & ~3;
    message->in.dataBits = size * 8;
    message->in.currentBit = 0;

    bool result = original(self, message);

    message->length = oldLength;
    message->in = oldIn;
    message->in.currentBit += oldLength;
    return result;
}

void print(lua_State *L, const char *text) {
    lua_getfield(L, globalsIndex, "print");
    pushString(L, text);
    call(L, 1, 0);
}

void removeTimer(lua_State *L) {
    int top = lua_gettop(L);
    lua_getfield(L, globalsIndex, "timer");
    lua_getfield(L, -1, "Remove");
    pushString(L, "PCMStream.Install");
    call(L, 1, 0);
    lua_settop(L, top);
}

// The vtable can only be reached through a connected client, so this runs until one joins
int install(lua_State *L) {
    if (hookedSlot) return 0;

    for (int i = 1; i <= maxPlayers; i++) {
        void *handler = clientHandler(i);
        if (!handler) continue;

        void **table = *static_cast<void ***>(handler);
        if (!platform::contains(engine, table) || !platform::contains(engine, table[processVoiceIndex])) {
            if (!warned) print(L, "[pcmstream] engine layout not recognised, voice hook not installed");
            warned = true;
            return 0;
        }

        original = reinterpret_cast<ProcessVoiceFn>(table[processVoiceIndex]);
        if (platform::writeSlot(&table[processVoiceIndex], (void *)&hookProcessVoice)) {
            hookedSlot = &table[processVoiceIndex];
            print(L, "[pcmstream] voice hook installed");
            removeTimer(L);
        }
        return 0;
    }

    return 0;
}

// Reads the player argument and returns its state, or null
Player *argumentPlayer(lua_State *L) {
    int type = lua_type(L, 1);
    if (type != typeTable && type != typeUserdata && type < typeCustom) return nullptr;

    int index = callMethod(L, 1, "EntIndex");
    int userID = callMethod(L, 1, "UserID");
    if (index < 1 || index > maxPlayers || userID < 0) return nullptr;
    return &playerAt(index, userID);
}

int setEffect(lua_State *L) {
    if (lua_gettop(L) < 2 || lua_type(L, 2) != typeString) {
        lua_pushboolean(L, 0);
        return 1;
    }

    const char *name = lua_tolstring(L, 2, nullptr);
    float value = lua_gettop(L) >= 3 && lua_type(L, 3) == typeNumber ? (float)lua_tonumber(L, 3) : 0;
    if (!(value > 0) || value > 100000) value = 0;

    for (int i = 0; i < effects::Count; i++) {
        if (std::strcmp(name, effects::names[i]) != 0) continue;

        Player *player = argumentPlayer(L);
        if (!player) {
            report("SetEffect: the first argument is not a valid player");
            lua_pushboolean(L, 0);
            return 1;
        }

        if (i == effects::Pitch && value > 0) value = std::max(0.5f, std::min(2.0f, value));
        player->chain.values[i] = value;
        lua_pushboolean(L, 1);
        return 1;
    }

    report("SetEffect: unknown effect ", name);
    lua_pushboolean(L, 0);
    return 1;
}

int setVoiceEffects(lua_State *L) {
    if (lua_gettop(L) < 2) {
        lua_pushboolean(L, 0);
        return 1;
    }

    Player *player = argumentPlayer(L);
    if (!player) {
        report("SetVoiceEffects: the first argument is not a valid player");
        lua_pushboolean(L, 0);
        return 1;
    }

    player->effectsToVoice = lua_toboolean(L, 2) != 0;
    lua_pushboolean(L, 1);
    return 1;
}

int clearEffects(lua_State *L) {
    if (lua_gettop(L) < 1) return 0;
    Player *player = argumentPlayer(L);
    if (player) player->chain.reset();
    return 0;
}

int isHooked(lua_State *L) {
    lua_pushboolean(L, hookedSlot != nullptr);
    return 1;
}

template <typename T>
bool load(const platform::Module &library, T &target, const char *name) {
    target = reinterpret_cast<T>(platform::symbol(library, name));
    if (!target) report("missing export: ", name);
    return target != nullptr;
}

bool loadLua() {
    platform::Module lua = platform::find("lua_shared");
    if (!lua.handle) {
        report("lua_shared not found");
        return false;
    }

    return load(lua, lua_getfield, "lua_getfield") && load(lua, lua_setfield, "lua_setfield")
        && load(lua, lua_createtable, "lua_createtable") && load(lua, lua_pushlstring, "lua_pushlstring")
        && load(lua, lua_pushnumber, "lua_pushnumber") && load(lua, lua_pushboolean, "lua_pushboolean")
        && load(lua, lua_pushvalue, "lua_pushvalue") && load(lua, lua_pushcclosure, "lua_pushcclosure")
        && load(lua, lua_pcall, "lua_pcall") && load(lua, lua_settop, "lua_settop")
        && load(lua, lua_gettop, "lua_gettop") && load(lua, lua_type, "lua_type")
        && load(lua, lua_tolstring, "lua_tolstring") && load(lua, lua_tonumber, "lua_tonumber")
        && load(lua, lua_toboolean, "lua_toboolean");
}

void addFunction(lua_State *L, const char *name, lua_CFunction function) {
    lua_pushcclosure(L, function, 0);
    lua_setfield(L, -2, name);
}

}

EXPORT int gmod13_open(lua_State *L) {
    if (!loadLua()) return 0;
    state = L;
    warned = false;

    engine = platform::find("engine");
#ifndef _WIN32
    if (!engine.handle) engine = platform::find("engine_client");
#endif

    typedef void *(*CreateInterfaceFn)(const char *, int *);
    CreateInterfaceFn createInterface = nullptr;
    if (engine.handle) load(engine, createInterface, "CreateInterface");
    engineServer = createInterface ? createInterface("VEngineServer021", nullptr) : nullptr;

    if (!engineServer) {
        report(engine.handle ? "could not get VEngineServer021" : "engine module not found");
        return 0;
    }

    lua_createtable(L, 0, 4);
    addFunction(L, "SetEffect", setEffect);
    addFunction(L, "SetVoiceEffects", setVoiceEffects);
    addFunction(L, "ClearEffects", clearEffects);
    addFunction(L, "IsHooked", isHooked);
    lua_setfield(L, globalsIndex, "pcmstream");

    int top = lua_gettop(L);
    lua_getfield(L, globalsIndex, "timer");
    lua_getfield(L, -1, "Create");
    pushString(L, "PCMStream.Install");
    lua_pushnumber(L, 0.1);
    lua_pushnumber(L, 0);
    lua_pushcclosure(L, install, 0);
    call(L, 4, 0);
    lua_settop(L, top);

    report("loaded, waiting for a player to join");
    return 0;
}

EXPORT int gmod13_close(lua_State *) {
    if (hookedSlot) {
        if (*hookedSlot == (void *)&hookProcessVoice) platform::writeSlot(hookedSlot, (void *)original);
        hookedSlot = nullptr;
    }

    for (Player &player : players) {
        player.userID = -1;
        player.codec.release();
        player.chain.reset();
    }

    state = nullptr;
    return 0;
}
