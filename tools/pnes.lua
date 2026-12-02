-- Mesen script for pnes log points. Loads logdata.lua's { lma, message }
-- entries -- LMA being the flat, bank-agnostic PRG-ROM offset of a log point --
-- and fires the message when the CPU executes the instruction sitting there.
--
-- log() call sites cost zero ROM bytes and zero cycles on hardware; this script
-- is the only place they have any effect at all. Needs Mesen's "Allow access to
-- I/O and OS functions" option, which dofile requires.

-- Keyed by LMA, and each value is a LIST: log() and pause() cost zero real
-- instructions, so two adjacent call sites routinely resolve to the same
-- "nearest real instruction" address. One entry per LMA would let whichever
-- loaded last silently hide the others.

local logByLma = {}

local memoryLayout = nil

-- Returns a `reset` function, so the overlay can be zeroed without reloading.

local function startStackTracking(stackTop, stackBottom, silentStackAmount)
    local totalBytes = stackTop - stackBottom + 1
    local maxDepth = 0

    local function onStackPointerWrite()
        local sp = emu.read16(0, emu.memType.nesMemory, false)
        if sp > stackTop or sp < stackBottom then return end

        local depth = stackTop - sp
        if depth > maxDepth then
            maxDepth = depth
            if maxDepth > silentStackAmount then
                local pct = math.floor(100 * maxDepth / totalBytes)
                emu.log(string.format("cstack: new high-water mark -- %d/%d bytes (%d%%)",
                    maxDepth, totalBytes, pct))
            end
        end
    end

    emu.addMemoryCallback(onStackPointerWrite, emu.callbackType.write,
        0, 1, emu.cpuType.nes, emu.memType.nesMemory)

    return function() maxDepth = 0 end
end

-- Named, contiguous regions of prg_ram, built once in startMemoryTracking, so a
-- stray value can be reported as the region it wandered into.
local function hunkNameFor(hunks, address)
    for _, hunk in ipairs(hunks) do
        if address <= hunk.upTo and (not hunk.start or address >= hunk.start) then
            return hunk.name
        end
    end
    return "unmapped memory"
end

local function startStackOverflowGuard(hunks, stackTop, stackBottom)
    local violated = false

    local function checkOnce()
        local sp = emu.read16(0, emu.memType.nesMemory, false)
        local isViolation = sp < stackBottom or sp > stackTop
        if isViolation and not violated then
            violated = true
            emu.log(string.format(
                "app: STACK OVERFLOW -- stack pointer settled at 0x%x, outside its reserved "
                .. "region [0x%x, 0x%x] -- now inside the %s region",
                sp, stackBottom, stackTop, hunkNameFor(hunks, sp)))
        elseif violated and not isViolation then
            violated = false
            emu.log(string.format("app: stack back within its reserved region (SP = 0x%x)", sp))
        end
    end

    emu.addEventCallback(checkOnce, emu.eventType.startFrame)

    return function() violated = false end
end

-- Reserved-memory-overwrite guard: catches the stack settling outside its own
-- region, in either direction -- link.ld pins __stack = __heap_start - 1, so
-- stack and heap sit back to back with no gap.
--
-- Deliberately not the per-write callback the high-water tracker uses: $00/$01
-- is two independent 8-bit writes, so a multi-byte SP update is often visible
-- mid-update here. Sampling once per settled frame sidesteps that rather than
-- trying to debounce it.
--
-- It does not attempt the reverse (a heap write into the stack hunk): an
-- ordinary heap write carries no signal that tells it apart from a normal stack
-- write to the same address.
local BOUNDARY_TAG_BYTES = 2 -- at EACH end (header, footer)

local HEAP_GRANULE = 8

local function heapCellTouched(touched, start, stop)
    for i = start, stop do
        if touched[i] then return true end
    end
    return false
end

-- One boolean per reserved byte, set the first time that byte is written. A bit
-- staying set after free() reuses the byte is intentional: this tracks the
-- cumulative footprint ever touched, which is the real answer to "how big does
-- the reservation need to be".
--
-- BOUNDARY_TAG_BYTES excludes malloc's own bookkeeping from both ends --
-- confirmed by disassembling a real build: a 2-byte header at the start of the
-- initial free chunk and a matching footer at its end. Only exact for that
-- initial state, since every free chunk gets its own pair once the heap
-- fragments; it then undercounts overhead rather than overcounting.
local function heapRunLengthEncoding(touched, heapSize)
    local parts = {}
    local usedRuns, usedQwords = 0, 0
    local runIsUsed, runLen = nil, 0
    local i = 1
    while i <= heapSize do
        local cellEnd = math.min(i + HEAP_GRANULE - 1, heapSize)
        local isUsed = heapCellTouched(touched, i, cellEnd)
        if isUsed then usedQwords = usedQwords + 1 end
        if runIsUsed == nil then
            runIsUsed, runLen = isUsed, 1
        elseif isUsed == runIsUsed then
            runLen = runLen + 1
        else
            if runIsUsed then usedRuns = usedRuns + 1 end
            parts[#parts + 1] = string.format("%s(%d)", runIsUsed and "u" or "e", runLen)
            runIsUsed, runLen = isUsed, 1
        end
        i = cellEnd + 1
    end
    if runIsUsed ~= nil then
        if runIsUsed then usedRuns = usedRuns + 1 end
        parts[#parts + 1] = string.format("%s(%d)", runIsUsed and "u" or "e", runLen)
    end
    return table.concat(parts, " "), usedRuns, usedQwords
end

local function startHeapTracking(heapStart, heapSize, silentHeapAmount)
    local usableStart = heapStart + BOUNDARY_TAG_BYTES
    local usableSize = heapSize - 2 * BOUNDARY_TAG_BYTES
    if usableSize <= 0 then
        usableStart = heapStart
        usableSize = heapSize
    end

    local totalQwords = math.ceil(usableSize / HEAP_GRANULE)
    local silentQwords = math.ceil(silentHeapAmount / HEAP_GRANULE)

    local touched = {}
    local lastReportedQwords = 0

    local function onHeapWrite(address)
        local offset = address - usableStart + 1
        if touched[offset] then return end
        touched[offset] = true

        local pattern, usedRuns, usedQwords = heapRunLengthEncoding(touched, usableSize)
        if usedQwords ~= lastReportedQwords then
            lastReportedQwords = usedQwords
            if usedQwords > silentQwords then
                local pct = math.floor(100 * usedQwords / totalQwords)
                emu.log(string.format("app: heap usage (%d/%d qwords) %d%%",
                    usedQwords, totalQwords, pct))
                if usedRuns > 1 then
                    emu.log("app: heap frag " .. pattern)
                end
            end

            if usedQwords == totalQwords then
                emu.log("app: heap exhausted -- every usable qword is now committed to some "
                    .. "chunk; grow __heap_default_limit (see demo/link.ld) or reduce allocations.")
            end
        end
    end

    emu.addMemoryCallback(onHeapWrite, emu.callbackType.write,
        usableStart, usableStart + usableSize - 1, emu.cpuType.nes, emu.memType.nesMemory)

    return function()
        touched = {}
        lastReportedQwords = 0
    end
end

local function buildHunks(memory)
    return {
        { name = "static (.data/.bss/.noinit)", upTo = memory.stackBottom - 1 },
        { name = "stack", start = memory.stackBottom, upTo = memory.stackTop },
        { name = "heap", start = memory.heapStart, upTo = memory.heapStart + memory.heapSize - 1 },
    }
end

local function startMemoryTracking(memory)
    emu.log(string.format("app: memory tracking active -- stack [0x%x, 0x%x] (%d bytes), heap [0x%x, 0x%x] (%d bytes)",
        memory.stackBottom, memory.stackTop, memory.stackTop - memory.stackBottom + 1,
        memory.heapStart, memory.heapStart + memory.heapSize - 1, memory.heapSize))
    local hunks = buildHunks(memory)
    local stackTotalBytes = memory.stackTop - memory.stackBottom + 1
    local resetStack = startStackTracking(memory.stackTop, memory.stackBottom,
        memory.silentStackAmount or stackTotalBytes)
    local resetOverflowGuard = startStackOverflowGuard(hunks, memory.stackTop, memory.stackBottom)
    local resetHeap = startHeapTracking(memory.heapStart, memory.heapSize,
        memory.silentHeapAmount or memory.heapSize)
    return function()
        resetStack()
        resetOverflowGuard()
        resetHeap()
    end
end

-- Profiler for profile()/profile_begin()/profile_end(). Counts emulated cycles,
-- so the script's own speed never skews a result.
local PROFILE_FRAME_MARKER = "Frame" -- its begin closes one per-frame sample
local PROFILE_HUD = true
local PROFILE_HUD_REFRESH_FRAMES = 15
local PROFILE_DUMP_KEY = nil  -- a Mesen key name, e.g. "F12": dumps to the log
local PROFILE_RESET_KEY = nil -- a Mesen key name: clears all samples
local PROFILE_CYCLE_KEYS = { "cpu.cycleCount", "masterClock" }

local profileByLma = {}
local profileNames = {}
local profileStats = {}
local profileCycleKey = nil
local profileFrameCycles = nil
local profileHasFrameMarker = false
local onProfileHit = nil

local function newProfileStat()
    return { depth = 0, start = 0, sum = 0, calls = 0, warned = false,
             frames = 0, totalCalls = 0, total = 0, max = 0, hist = {} }
end

local function readCycles()
    return emu.getState()[profileCycleKey]
end

-- Cycles of the k-th worst frame, k being `share` of all frames.
local function worstShare(st, share)
    local k = math.max(1, math.ceil(st.frames * share))
    local seen = 0
    for v = st.max, 0, -1 do
        local c = st.hist[v]
        if c then
            seen = seen + c
            if seen >= k then return v end
        end
    end
    return 0
end

local function framePercent(v)
    if not profileFrameCycles then return 0 end
    return 100 * v / profileFrameCycles
end

local function closeProfileFrame()
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        if st.depth > 0 and name ~= PROFILE_FRAME_MARKER then
            if not st.warned then
                st.warned = true
                emu.log("profile: " .. name .. " was still open at a frame boundary -- "
                    .. "an end marker was skipped; dropping that call")
            end
            st.depth = 0
        end
        if st.calls > 0 then
            local v = st.sum
            st.frames = st.frames + 1
            st.totalCalls = st.totalCalls + st.calls
            st.total = st.total + v
            if v > st.max then st.max = v end
            st.hist[v] = (st.hist[v] or 0) + 1
        end
        st.sum, st.calls = 0, 0
    end
end

onProfileHit = function(marks)
    local now = readCycles()
    for _, name in ipairs(marks.ends) do
        local st = profileStats[name]
        if st.depth > 0 then
            st.depth = st.depth - 1
            if st.depth == 0 then
                st.sum = st.sum + math.floor(now - st.start)
                st.calls = st.calls + 1
            end
        end
    end
    for _, name in ipairs(marks.begins) do
        if name == PROFILE_FRAME_MARKER then closeProfileFrame() end
        local st = profileStats[name]
        if st.depth == 0 then st.start = now end
        st.depth = st.depth + 1
    end
end

local function dumpProfile(reason)
    if #profileNames == 0 then return end
    emu.log(string.format("profile: report (%s) -- frame = %s cycles; 1%%/0.1%% = the "
        .. "cost the worst 1%%/0.1%% of frames reached", reason,
        profileFrameCycles and tostring(profileFrameCycles) or "unmeasured"))
    emu.log(string.format("profile: %-16s %7s %6s | %15s | %15s | %15s | %15s",
        "name", "frames", "calls", "avg", "1%", "0.1%", "worst"))
    local function cell(v)
        return string.format("%7d (%5.1f%%)", math.floor(v + 0.5), framePercent(v))
    end
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        if st.frames > 0 then
            emu.log(string.format("profile: %-16s %7d %6.2f | %s | %s | %s | %s",
                name, st.frames, st.totalCalls / st.frames,
                cell(st.total / st.frames), cell(worstShare(st, 0.01)),
                cell(worstShare(st, 0.001)), cell(st.max)))
        else
            emu.log(string.format("profile: %-16s       0 -- never completed", name))
        end
    end
end

local function resetProfileSamples()
    for _, name in ipairs(profileNames) do profileStats[name] = newProfileStat() end
end

-- An open scope means nothing after a state load or reset jumps time.
local function dropOpenProfileScopes()
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        st.depth, st.sum, st.calls = 0, 0, 0
    end
end

local function startProfiling(profiles)
    local state = emu.getState()
    for _, key in ipairs(PROFILE_CYCLE_KEYS) do
        if type(state[key]) == "number" then profileCycleKey = key break end
    end
    if not profileCycleKey then
        emu.log("profile: getState() has none of " .. table.concat(PROFILE_CYCLE_KEYS, ", ")
            .. " -- profiling disabled")
        return nil
    end

    local seen = {}
    for _, p in ipairs(profiles) do
        local marks = profileByLma[p.lma]
        if not marks then
            marks = { begins = {}, ends = {} }
            profileByLma[p.lma] = marks
        end
        table.insert(p.kind == "begin" and marks.begins or marks.ends, p.name)
        if not seen[p.name] then
            seen[p.name] = true
            profileNames[#profileNames + 1] = p.name
            profileStats[p.name] = newProfileStat()
        end
        if p.name == PROFILE_FRAME_MARKER then profileHasFrameMarker = true end
    end
    table.sort(profileNames, function(a, b)
        if a == PROFILE_FRAME_MARKER or b == PROFILE_FRAME_MARKER then
            return a == PROFILE_FRAME_MARKER
        end
        return a < b
    end)
    emu.log("profile: " .. #profileNames .. " scope(s) via getState()[\"" .. profileCycleKey
        .. "\"]" .. (profileHasFrameMarker and "" or
        " -- no " .. PROFILE_FRAME_MARKER .. " marker, so samples close at each video frame"))

    local hudLines = {}
    local hudCountdown = 0
    local lastFrameStart, lastFrameDelta = nil, nil
    local keyDown = {}

    local function keyPressed(key)
        if not key then return false end
        local ok, down = pcall(emu.isKeyPressed, key)
        down = ok and down
        local edge = down and not keyDown[key]
        keyDown[key] = down
        return edge
    end

    local function refreshHud()
        hudLines = { string.format("%-15s %5s %5s %5s %5s", "% of frame", "avg", "1%", ".1%", "max") }
        for _, name in ipairs(profileNames) do
            local st = profileStats[name]
            if st.frames > 0 then
                hudLines[#hudLines + 1] = string.format("%-15s %5.1f %5.1f %5.1f %5.1f",
                    name:sub(1, 15), framePercent(st.total / st.frames),
                    framePercent(worstShare(st, 0.01)), framePercent(worstShare(st, 0.001)),
                    framePercent(st.max))
            end
        end
    end

    emu.addEventCallback(function()
        local now = readCycles()
        if lastFrameStart then
            local delta = math.floor(now - lastFrameStart)
            if lastFrameDelta and math.abs(delta - lastFrameDelta) <= 2 then
                profileFrameCycles = delta
            end
            lastFrameDelta = delta
        end
        lastFrameStart = now

        if not profileHasFrameMarker then closeProfileFrame() end
        if keyPressed(PROFILE_DUMP_KEY) then dumpProfile("hotkey") end
        if keyPressed(PROFILE_RESET_KEY) then
            resetProfileSamples()
            emu.log("profile: samples cleared")
        end

        if not PROFILE_HUD then return end
        hudCountdown = hudCountdown - 1
        if hudCountdown <= 0 then
            hudCountdown = PROFILE_HUD_REFRESH_FRAMES
            refreshHud()
        end
        if #hudLines > 1 then
            for i, line in ipairs(hudLines) do
                emu.drawString(2, 2 + (i - 1) * 9, line, 0xFFFFFF, 0x40000000, 0, 1)
            end
        end
    end, emu.eventType.startFrame)

    emu.addEventCallback(function() dumpProfile("break") end, emu.eventType.codeBreak)
    emu.addEventCallback(function() dumpProfile("script stopped") end, emu.eventType.scriptEnded)
    emu.addEventCallback(dropOpenProfileScopes, emu.eventType.stateLoaded)
    emu.addEventCallback(resetProfileSamples, emu.eventType.reset)

    return resetProfileSamples
end

local RETRY_INTERVAL_FRAMES = 60
local framesUntilRetry = 0
local retryCallbackRef = nil

local function logDataPath()
    local romPath = emu.getRomInfo().path
    local romDir = romPath:match("^(.*[/\\])") or ""
    return romDir .. "logdata.lua"
end

local function tryLoadLogData()
    local ok, root = pcall(dofile, logDataPath())
    if not ok then
        return false, root -- root is the pcall error message here
    end
    if type(root) ~= "table" or type(root.logs) ~= "table" then
        return false, "logdata.lua did not return { logs = {...} }"
    end
    for _, entry in ipairs(root.logs) do
        local bucket = logByLma[entry.lma]
        if not bucket then
            bucket = {}
            logByLma[entry.lma] = bucket
        end
        table.insert(bucket, entry)
    end
    for _, bucket in pairs(logByLma) do
        table.sort(bucket, function(a, b) return a.line < b.line end)
    end
    emu.log("app: found " .. logDataPath() .. " -- " .. #root.logs .. " log point(s) active.")

    local resetMemoryTracking = nil
    if root.memory then
        memoryLayout = root.memory
        resetMemoryTracking = startMemoryTracking(memoryLayout)
    else
        emu.log("app: logdata.lua has no `memory` table -- stack/heap tracking disabled for this build.")
    end

    local resetProfiling = nil
    if root.profiles and #root.profiles > 0 then
        resetProfiling = startProfiling(root.profiles)
    end

    local resetRef
    resetRef = emu.addEventCallback(function()
        emu.removeEventCallback(resetRef, emu.eventType.startFrame)
        if resetMemoryTracking then resetMemoryTracking() end
        if resetProfiling then resetProfiling() end
        emu.reset()
    end, emu.eventType.startFrame)

    return true
end

local function onStartFrame()
    framesUntilRetry = framesUntilRetry - 1
    if framesUntilRetry > 0 then return end
    framesUntilRetry = RETRY_INTERVAL_FRAMES

    local loaded, err = tryLoadLogData()
    if loaded then
        emu.removeEventCallback(retryCallbackRef, emu.eventType.startFrame)
        retryCallbackRef = nil
    else
        emu.log("app: still can't load " .. logDataPath() .. " -- " .. tostring(err)
            .. " (build the NES target first, or enable \"Allow access to I/O "
            .. "and OS functions\" for this script if that's what's blocking it)")
    end
end

local loaded, err = tryLoadLogData()
if not loaded then
    emu.log("app: " .. logDataPath() .. " not found -- " .. tostring(err)
        .. ". It should exist before the script runs (produced by the NES build); "
        .. "will keep retrying.")
    retryCallbackRef = emu.addEventCallback(onStartFrame, emu.eventType.startFrame)
end

local WINDOW_BASE  = 0x6000
local WINDOW_COUNT = 5
local WINDOW_SIZE  = 0x2000
local WINDOW_END   = WINDOW_BASE + WINDOW_COUNT * WINDOW_SIZE - 1

local windowLmaBase = {}

local function refreshWindowMap()
    for i = 0, WINDOW_COUNT - 1 do
        local cpuAddr = WINDOW_BASE + i * WINDOW_SIZE
        local mapped = emu.convertAddress(cpuAddr, emu.memType.nesMemory, emu.cpuType.nes)
        if mapped and mapped.memType == emu.memType.nesPrgRom then
            windowLmaBase[i] = mapped.address
        else
            windowLmaBase[i] = nil
        end
    end
end

refreshWindowMap()

-- Write callbacks run before the write lands, so a bank select seen here still
-- maps to the old bank. Flag it and refresh on the next exec instead.
local windowMapDirty = false

local function markWindowMapDirty()
    windowMapDirty = true
end

local function readArgValue(arg)
    if arg.size == 1 then return emu.read(arg.address, emu.memType.nesMemory, arg.signed)
    elseif arg.size == 2 then return emu.read16(arg.address, emu.memType.nesMemory, arg.signed)
    else return emu.read32(arg.address, emu.memType.nesMemory, arg.signed)
    end
end

local function formatMessage(message, args)
    if not args or #args == 0 then return message end
    local i = 0
    return (message:gsub("%%[duxX]", function(spec)
        i = i + 1
        local arg = args[i]
        if not arg then return spec end
        local value = readArgValue(arg)
        if spec == "%x" then return string.format("%x", value) end
        if spec == "%X" then return string.format("%X", value) end
        return tostring(value)
    end))
end

local function onExec(address)
    if windowMapDirty then
        windowMapDirty = false
        refreshWindowMap()
    end

    local index  = math.floor((address - WINDOW_BASE) / WINDOW_SIZE)
    local base   = windowLmaBase[index]
    if not base then return end

    local lma = base + ((address - WINDOW_BASE) % WINDOW_SIZE)
    local marks = profileByLma[lma]
    if marks then onProfileHit(marks) end

    local bucket = logByLma[lma]
    if not bucket then return end

    local shouldBreak = false
    for _, entry in ipairs(bucket) do
        if entry.kind == "pause" then
            emu.log("app: pause() hit at " .. entry.file .. ":" .. entry.line)
            shouldBreak = true
        else
            local message = formatMessage(entry.message, entry.args)
            emu.log("log: " .. message)
            emu.displayMessage("log", message)
        end
    end
    if shouldBreak then emu.breakExecution() end
end

emu.addMemoryCallback(markWindowMapDirty, emu.callbackType.write,
    WINDOW_BASE, WINDOW_END, emu.cpuType.nes, emu.memType.nesMemory)

emu.addMemoryCallback(onExec, emu.callbackType.exec,
    WINDOW_BASE, WINDOW_END, emu.cpuType.nes, emu.memType.nesMemory)
