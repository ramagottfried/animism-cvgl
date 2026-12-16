-- annotations for cvgl C++ bindings
-- Put this file in your workspace so LuaLS can find it.

---@meta

-- ============================================================================
-- GLOBAL UTILITIES
-- ============================================================================

---Print colored text to the console.
---@param color string Color name (e.g. "red", "green", "blue", "yellow", "cyan", "magenta", "white", "reset", "bold")
---@param ... any Values to print
function printc(color, ...) end

---Cursor X, normalized 0-1 across the **screen** the piece renders -- not the window.
---The window shows the screen fitted inside it with black bars, and the cursor in a
---bar reads below 0 or above 1 (not clamped), so a shape drawn at mouseX(), mouseY()
---sits under the cursor: lua_shape and lua_bezier points are screen 0-1 too, whatever the
---camera's placement.
---Polled, not pushed: read it from update() at whatever rate you want (every
---"frame", every "timer" tick, or inside a "key"/"midi" handler). Mouse *clicks*
---arrive as "mouse" events instead. The value holds at its last position while
---the cursor is outside the window, since no move events are delivered there.
---@return number
function mouseX() end

---Cursor Y, normalized 0-1 down the screen (0 = top, as GLFW reports it); past 0-1
---over a bar, like mouseX.
---@return number
function mouseY() end

---Plot a value in the Analysis window's plots: one plot per `name`, one line per `id`, overlaid.
---Pass `analysis:id(i)` as `id` to line up with the analysis plots' labels; without it the
---name is a single series. Non-finite values are dropped. Callable from any tick source
---(frame, midi, osc, timer, key, mouse). The window opens the first time a name appears.
---@param name string
---@param value number
---@param id? integer
function plot(name, value, id) end

---What `lib.gl` checks a patch against: the address of every `/gl/` setting, and each user
---operation's image inputs in file order. nil under lua_cli and plain luajit.
---@type { addresses: string[], operations: table<string, string[]> }?
gl_settings = nil

---A position as the analysis reports it (0-1 over the analysed frame, Y UP: centroid_x/centroid_y,
---center_x/center_y) to screen 0-1 (top-left origin, Y down, as mouseX/mouseY and lua_shape
---points), through the placement of that camera (/video/<n>/fit and /video/<n>/area). Use it to
---draw a lua_shape or lua_bezier at a CV position:
---`local sx, sy = cameraToScreen(analysis:centroid_x(i), analysis:centroid_y(i))`.
---Before a placement exists, and in lua_cli, it is as if the frame filled the screen: (x, 1 - y).
---@param x number
---@param y number
---@return number sx
---@return number sy
function cameraToScreen(x, y) end

-- ============================================================================
-- MAP OSC (cvgl.MapOSC)
-- ============================================================================

---An OSC address. Any string passes; the project's generated osc_types.lua adds the engine's
---addresses as literals, which is what the editor completes.
---@alias OscAddress string

---@class cvgl.MapOSC
local MapOSC = {}

---Add a message to the bundle.
---@param address OscAddress OSC Address pattern (e.g., "/freq")
---@param ... number|string|boolean Values to add
function MapOSC:add(address, ...) end

---Set multiple messages from a table.
---@param t table<string, number|string|boolean|table> Table of address=value pairs
function MapOSC:set(t) end

---Clear all messages in the bundle.
function MapOSC:clear() end

---Print the contents of the bundle.
function MapOSC:print() end

---Check if an address exists in the bundle.
---@param address OscAddress
---@return boolean
function MapOSC:exists(address) end

---Get values for an address.
---@param address OscAddress
---@param default? any Optional default value if address doesn't exist
---@return any|table # If one value, returns it; if multiple, returns table.
function MapOSC:get(address, default) end

---Set the timetag for the bundle.
---@param tag number Integer timetag value
function MapOSC:setTimetag(tag) end

---Get the bundle's timetag.
---@return number
function MapOSC:getTimetag() end

---Compute a timetag with an offset from now.
---@param offset? number Seconds to add to current time (default 0)
---@return number
function MapOSC:computeTimetag(offset) end


-- ============================================================================
-- SUPERCOLLIDER MANAGER (cvgl.SuperColliderManager)
-- ============================================================================

---@class cvgl.SuperColliderManager
local SuperColliderManager = {}

---Verify the SC Manager instance (prints to console).
function SuperColliderManager:verify() end

---Get the next unique Node ID.
---`type` is recorded only so the full-pool leak sweep can name a leaked ID.
---@param type? string Optional synth/node type
---@return integer id  -1 when every ID is in use (the pool is full): nothing was allocated, send nothing
function SuperColliderManager:nextID(type) end

---Get a timestamp with offset.
---@param offset? number Seconds (default 0)
---@return number
function SuperColliderManager:timestamp(offset) end

---Get the immediate execution timetag (1).
---@return number
function SuperColliderManager:immediate() end


---Get or create a persistent ID for a named key.
---@param key string  persistent node key
---@param createIfMissing? boolean default false: an unknown key is not reserved
---@return integer id, boolean is_new  `-1, false` when the key is new and the ID pool is full (the key is not registered)
function SuperColliderManager:persistentID(key, createIfMissing) end

---Get a persistent value.
---@param key string  name of a persistent value (stored as a float)
---@param default? number (default 0)
---@return number
function SuperColliderManager:get(key, default) end

---Set a persistent value.
---@param key string  name of a persistent value (stored as a float)
---@param value number  stored as a 32-bit float
function SuperColliderManager:set(key, value) end

---Get the next ID in a ring definition.
---@param key string Ring key
---@param minVal number  first ID of the ring; also the starting value
---@param maxVal number  exclusive upper bound; the ring wraps back to `minVal` on reaching it
---@return number
function SuperColliderManager:nextRingID(key, minVal, maxVal) end

---Allocates a buffer for a node.
---Requires the caller to send /b_alloc, which is asynchronous. For control data
---that fits the pre-allocated pool, prefer poolBufferFor -- no alloc race.
---@param nodeID integer  node that owns the buffer/pool slot
---@return integer bufID
function SuperColliderManager:allocBuffer(nodeID) end

---Get the pool buffer a (node, synth arg name) pair uses, claiming one on first
---request. The same pair always gets the same buffer for the node's lifetime,
---so updates rewrite it in place instead of consuming the pool.
---`isNew` is true only on the call that claimed the slot; callers use it to
---decide whether the synth still needs pointing at the bufnum.
---Returns bufID -1 if the pool is exhausted or /envBufMap has not arrived.
---@param nodeID integer  node that owns the buffer/pool slot
---@param argName string Synth argument name, e.g. "ampTimeBuf"
---@return integer bufID, boolean isNew
function SuperColliderManager:poolBufferFor(nodeID, argName) end

---Set the pool slot count. Must match makeEnvBufPool's size on the sclang side
---and fit within the server's numBuffers. Drops existing claims.
---@param size integer  number of pool slots
function SuperColliderManager:configurePool(size) end

---Number of pool slots currently claimed. For diagnostics.
---@return integer
function SuperColliderManager:poolSlotsInUse() end

---Get the private chain bus a (node, link name) pair uses, claiming a run of
---`width` channels on first request -- the same contract as poolBufferFor, but
---with no server round-trip: a bus is an integer, so the allocator is a
---first-fit over the (base, channels) the boot script sends in /sc/chainBusPool.
---The owning node is normally the chain's GROUP, so freeing the group hands
---every link back through /n_end. Returns bus -1 if there is no free run that
---wide, the pair already holds another width, or the boot script has not been
---heard from yet.
---@param nodeID integer Usually the chain's group ID
---@param argName string Link name within the chain, e.g. "link1"
---@param width integer Channels to claim
---@return integer bus, boolean isNew
function SuperColliderManager:poolChainBusFor(nodeID, argName, width) end

---Chain-bus pool occupancy: total channels (0 if the boot script has not been
---heard from), channels claimed, and the longest free run.
---@return integer channels, integer in_use, integer largest_free
function SuperColliderManager:chainBusPool() end

---Node ID of the group dynamic voices are spawned into (config.json
---osc.voice_group). lib.sc uses this as the default `group`; it is the only
---group the app clears at startup, so the boot script's persistent fx synths
---in group 1 survive an app restart.
---@return integer
function SuperColliderManager:voiceGroup() end

---Node ID of a named group ("fx", "source", "decode", ...) declared in the
---boot script's `~groups` (proj/sc-dev/start_sc_server.scd), sent over
---/sc/groups on every SC boot. Returns -1 if that name hasn't been sent yet.
---lib.sc resolves spawn/order's `group` param through this.
---@param name string  group name from `~groups`
---@return integer
function SuperColliderManager:groupID(name) end

---Release everything a node holds -- ID, pool slots, owned buffers -- as if
---/n_end had arrived for it. For nodes that will never exist server-side, where
---no /n_end is coming: an abandoned spawn, or a persistent node (which never
---sends /n_end, so nothing else would ever reclaim it).
---@param node_id integer  node whose ID, pool slots and owned buffers are released
function SuperColliderManager:releaseNode(node_id) end

---Clear all node tracking state (IDs, persistent nodes, buffers).
---Call this when SC server restarts to resync state.
function SuperColliderManager:clearAllNodes() end

---Forget a persistent key (spawn_persistent key)
---@param key string  persistent key, as given to `spawn_persistent`
function SuperColliderManager:clearPersistentID(key) end

---Get the buffer ID for a given name.
---@param name SampleBufferName|string  sample buffer name (completed from the project's generated sample_types.lua); unknown names return 0 (the silent null buffer)
---@return integer
function SuperColliderManager:getSampleBufferIdByName(name) end

---Get the buffer ID for a given index.
---@param index integer  0-based position in the sample buffer list; out of range returns 0 (the silent null buffer)
---@return integer
function SuperColliderManager:getSampleBufferIdByIndex(index) end

---Get the number of sample buffers.
---@return integer
function SuperColliderManager:getSampleBufferCount() end

---Resolve a logical envelope-buffer pool slot to the real server bufnum,
---as reported by an incoming "/envBufMap" message. Returns 0 (null buffer)
---if this slot hasn't been reported yet.
---@param index integer  environment buffer pool slot as reported in `/envBufMap`; 0 (the null buffer) if not reported yet
---@return integer
function SuperColliderManager:getEnvBufId(index) end

---Global SuperCollider manager instance, injected from C++ at runtime.
---@type cvgl.SuperColliderManager
sc = sc


-- ============================================================================
-- ANALYSIS DATA (cvgl.AnalysisData)
-- ============================================================================

---@class cvgl.AnalysisData
local AnalysisData = {}

-- Methods

---Populate a MapOSC bundle with the current analysis data (legacy full dump).
---@param bundle cvgl.MapOSC  the bundle to fill
function AnalysisData:populate_bundle(bundle) end

---Get normalized contour points for a specific contour.
---@param i integer 1-based contour index
---@return table<{x: number, y: number}> list of points
function AnalysisData:contour_points(i) end

---Get the total number of contours detected.
---@return integer
function AnalysisData:num_contours() end

---Point sets, from a points model (`/cv/models`; the set is the model's name, e.g. "movenet").
---Positions are 0-1 of the frame, y up, as `contour_points`. Instance and point indices are
---1-based. A frame with no point sets (no CV) reads every set as empty; a name that is not a
---set otherwise raises an error listing the known ones.
---The started / continued / ended lists are against the last frame the cue ran; timer and osc
---ticks see the same lists, so handle them on "frame".
---@param set string
---@return integer
function AnalysisData:num_instances(set) end

---@param set string
---@return integer
function AnalysisData:num_points(set) end

---1-based index of a point by its name in the model's description; nil when the set reads empty.
---@param set string
---@param name string
---@return integer?
function AnalysisData:point_index(set, name) end

---@param set string
---@param i integer instance
---@param k integer point
---@return number 0 out of range
function AnalysisData:point_x(set, i, k) end

---@param set string
---@param i integer instance
---@param k integer point
---@return number 0 out of range
function AnalysisData:point_y(set, i, k) end

---@param set string
---@param i integer instance
---@param k integer point
---@return number 0 out of range
function AnalysisData:point_score(set, i, k) end

---An id that stays the same while the instance is tracked, and is never reused (0 is a real id).
---@param set string
---@param i integer
---@return integer -1 out of range
function AnalysisData:instance_id(set, i) end

---@param set string
---@param i integer
---@return number 0 out of range
function AnalysisData:instance_score(set, i) end

---The instance's label (a hand's "left" / "right"), from the set's decoder.labels.
---@param set string
---@param i integer
---@return string|nil nil when the set has no labels, or out of range
function AnalysisData:instance_label(set, i) end

---Centre x, centre y, width, height (0-1, y up).
---@param set string
---@param i integer
---@return number x, number y, number w, number h  all 0 out of range
function AnalysisData:box(set, i) end

---Instances (1-based indices) whose id the cue did not see in the last frame it ran.
---@param set string
---@return integer[]
function AnalysisData:instances_started(set) end

---Instances (1-based indices) whose id the cue saw in the last frame it ran.
---@param set string
---@return integer[]
function AnalysisData:instances_continued(set) end

---Ids (not indices: those instances are gone) seen in the last frame the cue ran and not in this one.
---@param set string
---@return integer[]
function AnalysisData:instances_ended(set) end

---Seconds (system clock, since the Unix epoch) when the camera handed this frame to the app,
---before analysis, so analysis load does not move it. Use differences between frames: a step
---in the system clock gives one bad gap. 0 when no frame was submitted (no camera).
---@return number
function AnalysisData:frame_time() end

---Seconds from the previous frame the CV engine accepted (any camera, analysed or not) to this
---one, by frame_time: the span a consecutive-frame value (DenseFlow's flow) covers. 0 on the
---first frame; <= 0 means no usable interval.
---@return number
function AnalysisData:frame_interval() end

---Width over height of the submitted frame, the scene centroid_x/centroid_y are fractions of:
---centroid_y(i) / aspect() is y in frame widths. 0 when no frame was submitted (no camera).
---@return number
function AnalysisData:aspect() end

-- Tracking Events (Lists of Indices)

---Get list of indices (1-based) for blobs that appeared (Note On) this frame.
---@return integer[]
function AnalysisData:noteOn_idx() end

---Get list of indices (1-based) for blobs that are sustained this frame.
---@return integer[]
function AnalysisData:sustain_idx() end

---Get list of indices (1-based) for blobs that disappeared (Note Off) this frame. Also closes every
---open contour on the first frame after a processor change, passthrough or `/cv/track/reset`.
---@return integer[]
function AnalysisData:noteOff_prev_idx() end

---Get list of IDs from the previous frame (for mapping noteOff_prev_idx to actual IDs).
---@return integer[]
function AnalysisData:prev_id() end


-- Properties (Getters taking a contour index)

---@param i integer 1-based contour index
---@return number
function AnalysisData:contour_area(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:hull_area(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return integer
function AnalysisData:hull_count(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:center_x(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:center_y(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:centroid_x(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:centroid_y(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:size_x(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:size_y(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:parent(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:parimeter(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:angle(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:eccentricity(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:rotrect_minor(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:rotrect_major(i) end

--- Sharpness: RMS image gradient / mean intensity over the contour. Independent of lighting and
--- contrast; 0 for near-black contours or a processor without the focus layers.
---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:focus(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:defect_dist_sum(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return integer
function AnalysisData:defect_count(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return integer
function AnalysisData:convex(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:elongation(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:verticality(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:centroid_dist(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:centroid_angle(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:defect_rel_depthweight(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:defect_rel_mean_angle(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:elapsed_contour(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:start_centroid_x(i) end

-- ============================================================================
-- CUE SYSTEM (cvgl.Cue)
-- ============================================================================

---@alias cvgl.CueSource "frame"|"timer"|"midi"|"osc"|"key"|"mouse"

---Main cue function. Called every frame, on incoming events (MIDI/OSC), and on timer ticks (if timer is running).
---
---**Arguments:**
---* `event`: Trigger data (cvgl.MapOSC) - MIDI message, OSC bundle, or empty for timer ticks
---* `analysis`: Latest CV frame (cvgl.AnalysisData) - Always present (cached)
---* `outputBundle`: Write commands here (cvgl.MapOSC)
---* `stateBundle`: Persists between frames (cvgl.MapOSC) - Thread-local
---* `cueTime`: Seconds since cue start (number)
---* `pieceTime`: Seconds since app start (number)
---* `source`: Trigger source (cvgl.CueSource) - "frame", "timer", "midi", or "osc"
---@alias cvgl.CueUpdate fun(event:cvgl.MapOSC, analysis:cvgl.AnalysisData, outputBundle:cvgl.MapOSC, stateBundle:cvgl.MapOSC, cueTime:number, pieceTime:number, source:cvgl.CueSource)

---@class cvgl.Cue
---@field init? fun(outputBundle:cvgl.MapOSC, stateBundle:cvgl.MapOSC, pieceTime:number) @Called once when cue loads. 'outputBundle' can set initial state.
---@field update? cvgl.CueUpdate
---@field close? fun(outputBundle:cvgl.MapOSC, stateBundle:cvgl.MapOSC, pieceTime:number) @Called on the outgoing cue just before the next one loads; its output is sent.

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:start_centroid_y(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:delta_centroid_x(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:delta_centroid_y(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:delta_centroid_dist(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:fill_ratio(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:solidity(i) end

---@param i integer  1-based contour index; out of range returns 0
---@return number
function AnalysisData:extent(i) end

---Get the tracked id of a contour (the idx -> id lookup); stable while the contour is tracked
---@param i integer 1-based contour index
---@return integer id
function AnalysisData:id(i) end


-- Dynamic Layers

---@return integer
function AnalysisData:num_layers() end

---@param idx integer Layer index (1-based)
---@return string?
function AnalysisData:layer_name(idx) end

--- Mean of a layer over the contour's filled area; 0 when no such layer was measured:
--- `analysis:layer_stat_mean("flow_x", i)`.
--- The layers are those of every processor in /cv/process, in list order; of two with one name,
--- the first.
--- DenseFlow: flow_x, flow_y (frame fractions per frame, y up), magnitude, divergence, curl (these
--- five count only the contour's moving pixels, flow above /cv/denseflow/thresh), moving (the share
--- of its pixels that move, 0 to 1), edge_strength, intensity.
--- The others: three color channels (/cv/color_mode: b g r, h l s or l a b), edge_strength,
--- intensity; Canny then adds edge. TextureSynthesis: synthesis_thresh.
--- A described image model (`models/<name>.json`): `<name>`, its mask, 0-255.
---@param layer string|integer Layer name, or index (1-based)
---@param contour_idx integer Contour index (1-based)
---@return number
function AnalysisData:layer_stat_mean(layer, contour_idx) end

---@param layer string|integer  layer name, or index (1-based); 0 when no such layer was measured
---@param contour_idx integer  contour index, 1-based; out of range returns 0
---@return number
function AnalysisData:layer_stat_var(layer, contour_idx) end

---@param layer string|integer  layer name, or index (1-based); 0 when no such layer was measured
---@param contour_idx integer  contour index, 1-based; out of range returns 0
---@return number
function AnalysisData:layer_stat_max(layer, contour_idx) end
