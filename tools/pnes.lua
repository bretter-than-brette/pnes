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

    -- SP mirrored from the written values: no emu.read16 call per write.
    local spLo = emu.read(0, emu.memType.nesMemory, false)
    local spHi = emu.read(1, emu.memType.nesMemory, false)

    local function onStackPointerWrite(address, value)
        if address == 0 then spLo = value else spHi = value end
        local sp = spHi * 256 + spLo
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

    local function resyncSp()
        spLo = emu.read(0, emu.memType.nesMemory, false)
        spHi = emu.read(1, emu.memType.nesMemory, false)
    end

    emu.addMemoryCallback(onStackPointerWrite, emu.callbackType.write,
        0, 1, emu.cpuType.nes, emu.memType.nesMemory)
    emu.addEventCallback(resyncSp, emu.eventType.stateLoaded)

    return function()
        maxDepth = 0
        resyncSp()
    end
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

-- One flag per HEAP_GRANULE-byte qword, set the first time any byte in it is
-- written. Never cleared on free(): this is the cumulative footprint.
--
-- BOUNDARY_TAG_BYTES excludes malloc's 2-byte header/footer on the initial free
-- chunk; once the heap fragments it undercounts overhead rather than over.
local function heapRunLengthEncoding(touched, totalQwords)
    local parts = {}
    local usedRuns = 0
    local runIsUsed, runLen = nil, 0
    for q = 0, totalQwords - 1 do
        local isUsed = touched[q] == true
        if runIsUsed == nil then
            runIsUsed, runLen = isUsed, 1
        elseif isUsed == runIsUsed then
            runLen = runLen + 1
        else
            if runIsUsed then usedRuns = usedRuns + 1 end
            parts[#parts + 1] = string.format("%s(%d)", runIsUsed and "u" or "e", runLen)
            runIsUsed, runLen = isUsed, 1
        end
    end
    if runIsUsed ~= nil then
        if runIsUsed then usedRuns = usedRuns + 1 end
        parts[#parts + 1] = string.format("%s(%d)", runIsUsed and "u" or "e", runLen)
    end
    return table.concat(parts, " "), usedRuns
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
    local usedQwords = 0

    -- Hot path: one table lookup for any already-touched qword. The O(heap)
    -- RLE only runs when a new qword appears, so at most totalQwords times.
    local function onHeapWrite(address)
        local q = (address - usableStart) // HEAP_GRANULE
        if touched[q] then return end
        touched[q] = true
        usedQwords = usedQwords + 1

        if usedQwords > silentQwords then
            local pct = math.floor(100 * usedQwords / totalQwords)
            emu.log(string.format("app: heap usage (%d/%d qwords) %d%%",
                usedQwords, totalQwords, pct))
            local pattern, usedRuns = heapRunLengthEncoding(touched, totalQwords)
            if usedRuns > 1 then
                emu.log("app: heap frag " .. pattern)
            end
        end

        if usedQwords == totalQwords then
            emu.log("app: heap exhausted -- every usable qword is now committed to some "
                .. "chunk; grow __heap_default_limit (see demo/link.ld) or reduce allocations.")
        end
    end

    emu.addMemoryCallback(onHeapWrite, emu.callbackType.write,
        usableStart, usableStart + usableSize - 1, emu.cpuType.nes, emu.memType.nesMemory)

    return function()
        touched = {}
        usedQwords = 0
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
-- Samples close at every video frame: a scope's figure is what it used of that
-- frame, never more. A scope running across a boundary splits there.
local PROFILE_FRAME_MARKER = "Frame" -- the main loop; frames it didn't run in aren't recorded
local PROFILE_HUD = true
local PROFILE_HUD_REFRESH_FRAMES = 15
local PROFILE_DUMP_KEY = nil  -- a Mesen key name, e.g. "F12": dumps to the log
local PROFILE_RESET_KEY = nil -- a Mesen key name: clears all samples
local PROFILE_CYCLE_KEYS = { "cpu.cycleCount", "masterClock" }
local PROFILE_HIST_BUCKET = 16 -- cycles per histogram bucket (~0.05% of a frame)
-- One main-loop pass (Frame begin to end) longer than this share of a frame
-- pauses Mesen there and logs that pass's scopes: past ~93% it misses the
-- vblank that takes its scroll. nil: never.
local PROFILE_BREAK_SHARE = 0.93

-- A driver script (tools/profile_headless.lua) sets PNES_OPTIONS before dofile.
local PNES_OPTS = rawget(_G, "PNES_OPTIONS") or {}
if PNES_OPTS.hud ~= nil then PROFILE_HUD = PNES_OPTS.hud end
if PNES_OPTS.breakShare ~= nil then PROFILE_BREAK_SHARE = PNES_OPTS.breakShare or nil end
-- Leave IRQ/NMI handler time out of every scope, and report it as its own row.
local PROFILE_EXCLUDE_INTERRUPTS = PNES_OPTS.excludeInterrupts or false
local PROFILE_INTERRUPTS_NAME = "(interrupts)"

local profileByLma = {}
local profileNames = {}
local profileStats = {}
local readCycles = nil
local profileFrameCycles = nil
local profileHasFrameMarker = false
local onProfileHit = nil

local function newProfileStat()
    return { depth = 0, start = 0, sum = 0, calls = 0, seen = false, warned = false,
             callStart = 0, callMax = 0, passSum = 0,
             frames = 0, totalCalls = 0, total = 0, max = 0, hist = {} }
end

-- getState() copies the whole emulator state, so only fall back to it.
local function pickCycleReader()
    if emu.getCpuCycleCount then
        for _, args in ipairs({ { emu.cpuType.nes }, {} }) do
            local ok, v = pcall(emu.getCpuCycleCount, table.unpack(args))
            if ok and type(v) == "number" then
                return function() return emu.getCpuCycleCount(table.unpack(args)) end,
                    "getCpuCycleCount()"
            end
        end
    end
    local state = emu.getState()
    for _, key in ipairs(PROFILE_CYCLE_KEYS) do
        if type(state[key]) == "number" then
            return function() return emu.getState()[key] end, "getState()[\"" .. key .. "\"]"
        end
    end
    return nil
end

-- Cycles of the k-th worst frame for each `share`, in one pass over the
-- bucketed histogram. Accurate to PROFILE_HIST_BUCKET cycles.
local function worstShares(st, shareA, shareB)
    local kA = math.max(1, math.ceil(st.frames * shareA))
    local kB = math.max(1, math.ceil(st.frames * shareB))
    local a, b = nil, nil
    local seen = 0
    for bucket = st.max // PROFILE_HIST_BUCKET, 0, -1 do
        local c = st.hist[bucket]
        if c then
            seen = seen + c
            local v = math.min(st.max, (bucket + 1) * PROFILE_HIST_BUCKET - 1)
            if not a and seen >= kA then a = v end
            if not b and seen >= kB then b = v end
            if a and b then break end
        end
    end
    return a or 0, b or 0
end

local function framePercent(v)
    if not profileFrameCycles then return 0 end
    return 100 * v / profileFrameCycles
end

-- The longest main-loop pass so far, and its scopes' cycles in that pass.
local worstPass = { cycles = 0, parts = {} }

local function trackWorstPass(d)
    if d <= worstPass.cycles then return end
    worstPass.cycles = d
    worstPass.parts = {}
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        if st.passSum > 0 and name ~= PROFILE_FRAME_MARKER then
            worstPass.parts[#worstPass.parts + 1] = { name = name, cycles = st.passSum }
        end
    end
end

-- A pass of length d just ended: if over PROFILE_BREAK_SHARE, log its scopes and pause.
local function breakOnLongPass(d)
    if not (PROFILE_BREAK_SHARE and profileFrameCycles) then return end
    if d < PROFILE_BREAK_SHARE * profileFrameCycles then return end
    local parts = {}
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        if st.passSum > 0 and name ~= PROFILE_FRAME_MARKER then
            parts[#parts + 1] = string.format("%s %d", name, st.passSum)
        end
    end
    emu.log(string.format("profile: long pass, %d cycles = %.0f%% of a frame -- %s",
        d, 100 * d / profileFrameCycles, table.concat(parts, ", ")))
    emu.breakExecution()
end

-- Closes one video frame's sample at cycle count now.
local function closeProfileFrame(now)
    for _, name in ipairs(profileNames) do   -- still running: its share up to here
        local st = profileStats[name]
        if st.depth > 0 then
            st.sum = st.sum + math.floor(now - st.start)
            st.start = now
            st.seen = true
        end
    end
    local fr = profileHasFrameMarker and profileStats[PROFILE_FRAME_MARKER]
    local inLoop = not fr or fr.seen or fr.calls > 0
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        if inLoop and (st.calls > 0 or st.seen) then
            local v = st.sum
            st.frames = st.frames + 1
            st.totalCalls = st.totalCalls + st.calls
            st.total = st.total + v
            if v > st.max then st.max = v end
            local bucket = v // PROFILE_HIST_BUCKET
            st.hist[bucket] = (st.hist[bucket] or 0) + 1
        end
        st.sum, st.calls, st.seen = 0, 0, false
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
                local d = math.floor(now - st.callStart)   -- one call, frame splits ignored
                if d > st.callMax then st.callMax = d end
                st.passSum = st.passSum + d
                if name == PROFILE_FRAME_MARKER then trackWorstPass(d); breakOnLongPass(d) end
            end
        end
    end
    for _, name in ipairs(marks.begins) do
        if name == PROFILE_FRAME_MARKER then   -- a new pass: its scopes start from zero
            for _, n in ipairs(profileNames) do profileStats[n].passSum = 0 end
        end
        local st = profileStats[name]
        if st.depth == 0 then st.start = now; st.callStart = now end
        st.depth = st.depth + 1
    end
end

local function dumpProfile(reason)
    if #profileNames == 0 then return end
    emu.log(string.format("profile: report (%s) -- frame = %s cycles; 1%%/0.1%% = the "
        .. "cost the worst 1%%/0.1%% of frames reached", reason,
        profileFrameCycles and tostring(profileFrameCycles) or "unmeasured"))
    emu.log(string.format("profile: %-16s %7s %6s | %15s | %15s | %15s | %15s | %9s",
        "name", "frames", "calls", "avg", "1%", "0.1%", "worst", "slowest call"))
    local function cell(v)
        return string.format("%7d (%5.1f%%)", math.floor(v + 0.5), framePercent(v))
    end
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        if st.frames > 0 then
            local p1, p01 = worstShares(st, 0.01, 0.001)
            emu.log(string.format("profile: %-16s %7d %6.2f | %s | %s | %s | %s | %9d",
                name, st.frames, st.totalCalls / st.frames,
                cell(st.total / st.frames), cell(p1), cell(p01), cell(st.max), st.callMax))
        else
            emu.log(string.format("profile: %-16s       0 -- never completed", name))
        end
    end
end

local function dumpWorstPass()
    if worstPass.cycles == 0 then return end
    emu.log(string.format("profile: worst pass, %d cycles = %.1f%% of a frame", worstPass.cycles,
        framePercent(worstPass.cycles)))
    for _, part in ipairs(worstPass.parts) do
        emu.log(string.format("profile:   %-16s %7d (%5.1f%%)", part.name, part.cycles,
            framePercent(part.cycles)))
    end
end

-- For a driver script: the report, the worst pass, and a CSV of every scope.
PNES_PROFILE = {
    dump = function(reason) dumpProfile(reason); dumpWorstPass() end,
    worstPassCycles = function() return worstPass.cycles end,
    frameCycles = function() return profileFrameCycles end,
    csv = function(path)
        local f = io.open(path, "w")
        if not f then return false end
        f:write("name,frames,calls_per_frame,avg,p1,p01,worst,slowest_call,frame_cycles\n")
        for _, name in ipairs(profileNames) do
            local st = profileStats[name]
            if st.frames > 0 then
                local p1, p01 = worstShares(st, 0.01, 0.001)
                f:write(string.format("%s,%d,%.2f,%d,%d,%d,%d,%d,%d\n", name, st.frames,
                    st.totalCalls / st.frames, math.floor(st.total / st.frames + 0.5),
                    p1, p01, st.max, st.callMax, profileFrameCycles or 0))
            end
        end
        f:close()
        return true
    end,
}

local function resetProfileSamples()
    for _, name in ipairs(profileNames) do profileStats[name] = newProfileStat() end
    worstPass = { cycles = 0, parts = {} }
end

-- An open scope means nothing after a state load or reset jumps time.
local function dropOpenProfileScopes()
    for _, name in ipairs(profileNames) do
        local st = profileStats[name]
        st.depth, st.sum, st.calls = 0, 0, 0
    end
end

-- Interrupt time: an IRQ/NMI event fires with the handler about to run and its
-- return address stacked; the handler ends when the CPU executes that address
-- again with the stack back where it was. Nested interrupts stack up.
local interruptCycles = 0   -- handler cycles so far, outermost interrupts only
local openInterrupts = {}
local INTERRUPT_ENTRY_CYCLES = 7

local function startInterruptTracking(rawCycles)
    local function onInterrupt()
        local state = emu.getState()
        local sp = state["cpu.sp"]
        local lo = emu.read(0x100 + ((sp + 2) & 0xFF), emu.memType.nesMemory, false)
        local hi = emu.read(0x100 + ((sp + 3) & 0xFF), emu.memType.nesMemory, false)
        local entry = { start = rawCycles() - INTERRUPT_ENTRY_CYCLES, ret = hi * 256 + lo,
                        sp = (sp + 3) & 0xFF }
        local function onReturn()
            local top = openInterrupts[#openInterrupts]
            if top ~= entry or emu.getState()["cpu.sp"] ~= entry.sp then return end
            emu.removeMemoryCallback(entry.ref, emu.callbackType.exec, entry.ret, entry.ret,
                emu.cpuType.nes, emu.memType.nesMemory)
            openInterrupts[#openInterrupts] = nil
            if #openInterrupts == 0 then
                local d = math.floor(rawCycles() - entry.start)
                interruptCycles = interruptCycles + d
                local st = profileStats[PROFILE_INTERRUPTS_NAME]
                st.sum = st.sum + d
                st.calls = st.calls + 1
                st.passSum = st.passSum + d
                if d > st.callMax then st.callMax = d end
            end
        end
        entry.ref = emu.addMemoryCallback(onReturn, emu.callbackType.exec, entry.ret, entry.ret,
            emu.cpuType.nes, emu.memType.nesMemory)
        openInterrupts[#openInterrupts + 1] = entry
    end
    emu.addEventCallback(onInterrupt, emu.eventType.irq)
    emu.addEventCallback(onInterrupt, emu.eventType.nmi)
    emu.addEventCallback(function() openInterrupts = {} end, emu.eventType.reset)
    emu.addEventCallback(function() openInterrupts = {} end, emu.eventType.stateLoaded)

    -- Main-thread cycles: interrupt time so far, and any still running, left out.
    return function()
        local now = rawCycles()
        local open = openInterrupts[1]
        return now - interruptCycles - (open and (now - open.start) or 0)
    end
end

local function startProfiling(profiles)
    local cycleSource
    local rawCycles
    rawCycles, cycleSource = pickCycleReader()
    if not rawCycles then
        emu.log("profile: no getCpuCycleCount(), and getState() has none of "
            .. table.concat(PROFILE_CYCLE_KEYS, ", ") .. " -- profiling disabled")
        return nil
    end
    readCycles = rawCycles
    if PROFILE_EXCLUDE_INTERRUPTS then
        readCycles = startInterruptTracking(rawCycles)
        cycleSource = cycleSource .. ", interrupts excluded"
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
    if PROFILE_EXCLUDE_INTERRUPTS then
        profileNames[#profileNames + 1] = PROFILE_INTERRUPTS_NAME
        profileStats[PROFILE_INTERRUPTS_NAME] = newProfileStat()
    end
    emu.log("profile: " .. #profileNames .. " scope(s) via " .. cycleSource
        .. (profileHasFrameMarker and "" or
        " -- no " .. PROFILE_FRAME_MARKER .. " marker, so every video frame is recorded"))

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
                local p1, p01 = worstShares(st, 0.01, 0.001)
                hudLines[#hudLines + 1] = string.format("%-15s %5.1f %5.1f %5.1f %5.1f",
                    name:sub(1, 15), framePercent(st.total / st.frames),
                    framePercent(p1), framePercent(p01), framePercent(st.max))
            end
        end
    end

    emu.addEventCallback(function()
        local now = rawCycles()
        if lastFrameStart then
            local delta = math.floor(now - lastFrameStart)
            if lastFrameDelta and math.abs(delta - lastFrameDelta) <= 2 then
                profileFrameCycles = delta
            end
            lastFrameDelta = delta
        end
        lastFrameStart = now

        closeProfileFrame(readCycles())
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

-- Exec callbacks sit only on the CPU addresses a log/profile point can occupy,
-- never across the whole PRG window: a Lua call per executed instruction is
-- what used to choke Mesen. Each LMA's offset is watched in every window, and
-- the hit resolves its real LMA through the current bank mapping.
local WINDOW_BASE  = 0x6000
local WINDOW_COUNT = 5
local WINDOW_SIZE  = 0x2000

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
    local mapped = emu.convertAddress(address, emu.memType.nesMemory, emu.cpuType.nes)
    if not mapped or mapped.memType ~= emu.memType.nesPrgRom then return end
    local lma = mapped.address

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

-- Contiguous offsets merge into one range, keeping the callback count low.
local function watchLmas()
    local offsets, sorted = {}, {}
    local function add(lma)
        local off = lma % WINDOW_SIZE
        if not offsets[off] then
            offsets[off] = true
            sorted[#sorted + 1] = off
        end
    end
    for lma in pairs(logByLma) do add(lma) end
    for lma in pairs(profileByLma) do add(lma) end
    table.sort(sorted)

    local ranges = {}
    for _, off in ipairs(sorted) do
        local last = ranges[#ranges]
        if last and off == last[2] + 1 then
            last[2] = off
        else
            ranges[#ranges + 1] = { off, off }
        end
    end

    for w = 0, WINDOW_COUNT - 1 do
        local base = WINDOW_BASE + w * WINDOW_SIZE
        for _, r in ipairs(ranges) do
            emu.addMemoryCallback(onExec, emu.callbackType.exec,
                base + r[1], base + r[2], emu.cpuType.nes, emu.memType.nesMemory)
        end
    end
    emu.log(string.format("app: watching %d address range(s) per PRG window", #ranges))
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
        if not resetProfiling then profileByLma = {} end
    end

    watchLmas()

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
