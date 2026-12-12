-- Headless profiler: replays an input file through demo.nes in Mesen's test
-- runner and reports pnes.lua's profile() scopes. No window, no audio.
--
--   mesen --testRunner tools/profile_headless.lua builds/cmake-build-nes-debug/demo.nes
--
-- Environment (all optional):
--   PNES_INPUTS  input file (default tools/inputs/multiplayer.txt)
--   PNES_OUT     CSV path (default profile.csv beside the ROM)
--   PNES_BUDGET  worst Frame pass allowed, as a share of a frame (e.g. 0.9):
--                over it the run exits 2
--   PNES_STATE   write game state each frame to this file (players, camera,
--                death, a coin-plane checksum): diff two runs to prove an
--                optimisation changed no behaviour
--
-- Input file: one entry per line, '#' starts a comment.
--   N P1 P2       hold P1/P2 for N frames. Buttons: A B S(elect) T(start)
--                 U D L R, run together ("RB"); "." for none
--   @repeat N ... @end   repeat the lines between, nestable
--   |0|RLDUTSBA|RLDUTSBA|   one FM2 frame (FCEUX/TAS format): any char but
--                 '.' or ' ' presses that position's button
-- Frames count from the reset pnes.lua does once logdata.lua is loaded.

local scriptDir = (debug.getinfo(1, "S").source:match("^@(.*[/\\])")) or "./"
local romDir = emu.getRomInfo().path:match("^(.*[/\\])") or "./"

local inputPath = os.getenv("PNES_INPUTS") or (scriptDir .. "inputs/multiplayer.txt")
local csvPath   = os.getenv("PNES_OUT") or (romDir .. "profile.csv")
local budget    = tonumber(os.getenv("PNES_BUDGET") or "")

-- Everything pnes.lua logs goes to a full log; the report lines also to stdout.
local fullLog = io.open(romDir .. "profile.log", "w")
local mesenLog = emu.log
emu.log = function(s)
    s = tostring(s)
    if fullLog then fullLog:write(s, "\n"); fullLog:flush() end
    if s:match("^profile:") or s:match("^headless:") then io.stdout:write(s, "\n"); io.stdout:flush() end
    mesenLog(s)
end

local function fail(msg)
    emu.log("headless: " .. msg)
    emu.stop(1)
end

-- --- Input file -----------------------------------------------------------

local LETTERS = { A = "a", B = "b", S = "select", T = "start", U = "up", D = "down", L = "left", R = "right" }
local FM2_ORDER = { "right", "left", "down", "up", "start", "select", "b", "a" }

local function parseButtons(word, where)
    local b = {}
    if word == "." then return b end
    for c in word:upper():gmatch(".") do
        local name = LETTERS[c]
        if not name then error(where .. ": unknown button '" .. c .. "'") end
        b[name] = true
    end
    return b
end

local function parseFm2Pad(field)
    local b = {}
    for i = 1, #FM2_ORDER do
        local c = field:sub(i, i)
        if c ~= "" and c ~= "." and c ~= " " then b[FM2_ORDER[i]] = true end
    end
    return b
end

local function loadInputs(path)
    local f = io.open(path, "r")
    if not f then return nil, "can't open " .. path end
    local frames = {}
    local stack = { { lines = {} } }
    local lineNo = 0
    for line in f:lines() do
        lineNo = lineNo + 1
        local where = path .. ":" .. lineNo
        if line:sub(1, 1) == "|" then
            local _, p1, p2 = line:match("^|([^|]*)|([^|]*)|([^|]*)")
            table.insert(stack[#stack].lines, { n = 1, p1 = parseFm2Pad(p1 or ""), p2 = parseFm2Pad(p2 or "") })
        else
            line = line:gsub("#.*", ""):match("^%s*(.-)%s*$")
            if line ~= "" then
                local rep = line:match("^@repeat%s+(%d+)$")
                if rep then
                    table.insert(stack, { lines = {}, times = tonumber(rep) })
                elseif line == "@end" then
                    if #stack < 2 then f:close(); return nil, where .. ": @end without @repeat" end
                    local block = table.remove(stack)
                    table.insert(stack[#stack].lines, block)
                else
                    local n, p1, p2 = line:match("^(%d+)%s+(%S+)%s*(%S*)$")
                    if not n then f:close(); return nil, where .. ": expected 'N P1 P2'" end
                    local ok, a = pcall(parseButtons, p1, where)
                    local ok2, b = pcall(parseButtons, p2 ~= "" and p2 or ".", where)
                    if not (ok and ok2) then f:close(); return nil, ok and b or a end
                    table.insert(stack[#stack].lines, { n = tonumber(n), p1 = a, p2 = b })
                end
            end
        end
    end
    f:close()
    if #stack ~= 1 then return nil, path .. ": @repeat without @end" end

    local function expand(lines)
        for _, e in ipairs(lines) do
            if e.lines then
                for _ = 1, e.times do expand(e.lines) end
            else
                for _ = 1, e.n do frames[#frames + 1] = { e.p1, e.p2 } end
            end
        end
    end
    expand(stack[1].lines)
    return frames
end

local frames, err = loadInputs(inputPath)
if not frames then return fail(err) end
emu.log(string.format("headless: %d frame(s) of input from %s", #frames, inputPath))

-- --- Profiler -------------------------------------------------------------

PNES_OPTIONS = { hud = false, breakShare = false, excludeInterrupts = true }
dofile(scriptDir .. "pnes.lua")
if not PNES_PROFILE then return fail("pnes.lua has no PNES_PROFILE hook") end

-- --- State trace ------------------------------------------------------------

local statePath = os.getenv("PNES_STATE")
local stateFile, stateVars = nil, {}
if statePath then
    -- Work-RAM labels from demo.mlb, by mangled name: build-independent addresses.
    local WANT = { "player1", "player2", "cameraX", "cameraY", "playerDied", "DynData" }
    local found = {}
    local mlb = io.open(emu.getRomInfo().path:gsub("%.nes$", ".mlb"), "r")
    if not mlb then return fail("PNES_STATE needs demo.mlb beside the ROM") end
    for line in mlb:lines() do
        local a, b, name = line:match("^W:(%x+)%-?(%x*):(.+)$")
        if a then
            for _, w in ipairs(WANT) do
                if name:match("level%d+" .. w .. "E$") then
                    found[w] = { first = 0x6000 + tonumber(a, 16),
                                 last = 0x6000 + tonumber(b ~= "" and b or a, 16) }
                end
            end
        end
    end
    mlb:close()
    for _, w in ipairs(WANT) do
        if not found[w] then return fail("PNES_STATE: no label for " .. w .. " in demo.mlb") end
        stateVars[#stateVars + 1] = { name = w, first = found[w].first, last = found[w].last }
    end
    stateFile = io.open(statePath, "w")
end

local function writeState()
    local parts = { tostring(frame) }
    for _, v in ipairs(stateVars) do
        if v.last - v.first >= 32 then   -- big: a checksum
            local sum = 0
            for a = v.first, v.last do
                sum = (sum * 31 + emu.read(a, emu.memType.nesMemory, false)) % 4294967291
            end
            parts[#parts + 1] = v.name .. "=#" .. sum
        else
            local hex = {}
            for a = v.first, v.last do hex[#hex + 1] = string.format("%02x", emu.read(a, emu.memType.nesMemory, false)) end
            parts[#parts + 1] = v.name .. "=" .. table.concat(hex)
        end
    end
    stateFile:write(table.concat(parts, " "), "\n")
end

-- --- Replay ---------------------------------------------------------------

local frame = nil        -- nil until the reset; then the input frame being played
local framesSeen = 0
local EMPTY = {}

emu.addEventCallback(function() frame = 0 end, emu.eventType.reset)

local stateWritten = false

emu.addEventCallback(function()
    if not frame then return end
    -- The poll is the top of the game loop: state there is between updates.
    if stateFile and frame > 0 and not stateWritten then writeState(); stateWritten = true end
    local f = frames[frame] or { EMPTY, EMPTY }
    emu.setInput(f[1], 0)
    emu.setInput(f[2], 1)
end, emu.eventType.inputPolled)

local function finish()
    if stateFile then stateFile:close(); stateFile = nil end
    PNES_PROFILE.dump("end of input")
    if PNES_PROFILE.csv(csvPath) then emu.log("headless: wrote " .. csvPath) end
    local code = 0
    local frameMax = PNES_PROFILE.worstPassCycles and PNES_PROFILE.worstPassCycles()
    local frameCycles = PNES_PROFILE.frameCycles and PNES_PROFILE.frameCycles()
    if budget and frameMax and frameCycles and frameCycles > 0 and frameMax > budget * frameCycles then
        emu.log(string.format("headless: worst pass %d > budget %.0f%% of %d", frameMax, budget * 100, frameCycles))
        code = 2
    end
    if fullLog then fullLog:close(); fullLog = nil end
    emu.stop(code)
end

emu.addEventCallback(function()
    framesSeen = framesSeen + 1
    if not frame then
        if framesSeen > 600 then return fail("no reset from pnes.lua -- was logdata.lua loaded?") end
        return
    end
    stateWritten = false
    frame = frame + 1
    if frame > #frames then finish() end
end, emu.eventType.startFrame)
