--[[
  acTweaker Driver - put the driver where they belong, on the car itself.

  The exporter ships the SAME driver pose to every car: all thirteen exported so far have a
  byte-identical driver_base_pos.knh, so a pedal car and a lifted truck seat their driver in
  exactly the same place. That is what this fixes.

  RUN IT IN A PRACTICE SESSION. Content Manager's "Custom Showroom" is CM's own renderer and
  has no AC apps. In Practice the app sidebar is on the right screen edge, and F7 gives a
  free camera to get a look at the cockpit.

  WHAT IT EDITS: driver_base_pos.knh, a node tree of name + 4x4 matrix + child count. The
  whole driver hangs off DRIVER:RIG_Center, so moving that one bone seats the driver; the
  arms and hands are separate bones under it.

  IT PREVIEWS LIVE. Each bone is matched to its node in the loaded car, and moving a bone
  writes straight into that node's transformation matrix - so the driver moves as you drag,
  and nothing has to be saved or reloaded to see it. The first version did not do this and
  was judged "only so useful" as a result, which was fair: a marker that moves while the
  driver does not is a drawing, not an editor.

  The live edit touches the SCENE ONLY. Nothing is written to disk until Save, and the
  changes vanish on the next car reload if you do not save - which is the right way round
  for something being nudged by eye.

  POSITION ONLY, DELIBERATELY. Rotation matters for getting hands onto a wheel and is the
  obvious next step, but this rewrites a binary file nobody can eyeball, so it does one
  thing. The format was proved byte-exact on twelve real files before any of this was
  written, and the original is backed up before the first save.

  INTERACTION IS IN script.update, NOT the window - raycasting midway through building an
  ImGui window is what broke the flames app's interface.
]]

local HANDLE = 0.16
local GRAB = 0.035
local MARKER = 0.022

--- Bones whose names contain any of these are hidden unless "all bones" is ticked. Fingers
--- and helmet parts are 40 of the 71 nodes and none of them is what anyone came here for.
local CLUTTER = { 'Thumb', 'Index', 'Middle', 'Ring', 'Pinky', 'HELMET', 'FBX:', 'MODEL:' }

local AXES = {
  { key = 'x', unit = vec3(1, 0, 0), colour = rgbm(0.90, 0.35, 0.35, 1) },
  { key = 'y', unit = vec3(0, 1, 0), colour = rgbm(0.45, 0.85, 0.45, 1) },
  { key = 'z', unit = vec3(0, 0, 1), colour = rgbm(0.40, 0.60, 0.95, 1) },
}

--- Forward declaration: load() reverts the scene through this, and it is defined after the
--- file reading it belongs with.
local applyAllLive

local bones = nil            -- flat list: {name, m, orig, parent, depth, live}
local liveCount = 0          -- how many bones were matched to a node in the loaded car
local shown = nil            -- indices worth listing
local carID, note = nil, ''
local selected = 0
local dirty = false
local showAll = false
local drag = nil
local hovered = nil

----------------------------------------------------------------- matrices

local function matMul(a, b)
  local o = {}
  for r = 0, 3 do
    for c = 0, 3 do
      o[r * 4 + c + 1] = a[r * 4 + 1] * b[c + 1] + a[r * 4 + 2] * b[4 + c + 1]
                       + a[r * 4 + 3] * b[8 + c + 1] + a[r * 4 + 4] * b[12 + c + 1]
    end
  end
  return o
end

local function copy(m)
  local o = {}
  for i = 1, 16 do o[i] = m[i] end
  return o
end

--- A bone's transform relative to the car, by walking up to the root.
local function accumulated(i)
  local m = copy(bones[i].m)
  local p = bones[i].parent
  while p > 0 do
    m = matMul(m, bones[p].m)
    p = bones[p].parent
  end
  return m
end

------------------------------------------------------------------- the file

local function carFolder()
  return ac.getFolder(ac.FolderID.ContentCars) .. '/' .. ac.getCarID(0)
end

local function posePath()
  return carFolder() .. '/driver_base_pos.knh'
end

local function isClutter(name)
  for i = 1, #CLUTTER do
    if name:find(CLUTTER[i], 1, true) then return true end
  end
  return false
end

local function rebuildShown()
  shown = {}
  for i = 1, #bones do
    if showAll or not isClutter(bones[i].name) then
      shown[#shown + 1] = i
    end
  end
end

local function load()
  carID = ac.getCarID(0)
  bones, selected, dirty, drag = {}, 0, false, nil

  local data = io.load(posePath())
  if data == nil then
    note = 'no driver_base_pos.knh on this car'
    shown = {}
    return
  end

  -- name length, name, 16 floats, child count, then that many children.
  local pos = 1

  local function node(parent, depth)
    local n
    n, pos = string.unpack('<i4', data, pos)
    local name = data:sub(pos, pos + n - 1)
    pos = pos + n

    local m = {}
    for i = 1, 16 do
      m[i], pos = string.unpack('<f', data, pos)
    end

    local kids
    kids, pos = string.unpack('<i4', data, pos)

    bones[#bones + 1] = { name = name, m = m, orig = copy(m),
                          parent = parent, depth = depth }
    local me = #bones
    for _ = 1, kids do node(me, depth + 1) end
    return me
  end

  local ok, problem = pcall(node, 0, 0)
  if not ok then
    bones, shown = {}, {}
    note = 'could not read the pose file: ' .. tostring(problem)
    return
  end

  -- Match each bone to its node in the car that is actually loaded. getTransformationRaw
  -- returns a REFERENCE to the node's matrix, and is documented to return nil when the
  -- lookup found nothing - which is the only honest way to tell a missing node from a
  -- node that simply has not moved yet.
  local root = ac.findNodes('carRoot:0')
  liveCount = 0

  for i = 1, #bones do
    local found = root and root:findNodes(bones[i].name)
    local matrix = found and found:getTransformationRaw() or nil
    bones[i].live = matrix
    if matrix ~= nil then liveCount = liveCount + 1 end
  end

  rebuildShown()

  -- PUSH THE FILE BACK INTO THE SCENE. Normally a no-op, because the car was built from this
  -- same file - but "Reload from file" is how you abandon a set of edits, and without this the
  -- bones went back to what is on disk while the DRIVER stayed where he had been dragged. The
  -- app then disagreed with the car until the next reload, which is the opposite of what a
  -- revert is for.
  applyAllLive()

  note = string.format('%d bones (%d shown), %d live', #bones, #shown, liveCount)

  for i = 1, #bones do
    if bones[i].name:find('RIG_Center', 1, true) then selected = i break end
  end
end

--- Push a bone's translation into the loaded car, so the driver moves as you drag.
local function applyLive(i)
  local b = bones[i]
  if b.live == nil then return end
  b.live.position = vec3(b.m[13], b.m[14], b.m[15])
end

function applyAllLive()
  for i = 1, #bones do applyLive(i) end
end


local function save()
  local out = {}

  -- children are contiguous in the list and each knows its parent, so writing back in the
  -- same order reproduces the same tree - which the round-trip check proved byte for byte
  local function kidsOf(i)
    local n = 0
    for k = 1, #bones do
      if bones[k].parent == i then n = n + 1 end
    end
    return n
  end

  for i = 1, #bones do
    local b = bones[i]
    out[#out + 1] = string.pack('<i4', #b.name)
    out[#out + 1] = b.name
    for k = 1, 16 do
      out[#out + 1] = string.pack('<f', b.m[k])
    end
    out[#out + 1] = string.pack('<i4', kidsOf(i))
  end

  local blob = table.concat(out)
  local backup = posePath() .. '.bak'

  -- back up once, and never overwrite the backup - the point of it is the ORIGINAL pose,
  -- not the state before the most recent edit
  if not io.exists(backup) then
    local was = io.load(posePath())
    if was ~= nil then io.save(backup, was) end
  end

  if io.save(posePath(), blob) then
    dirty = false
    note = string.format('saved - reload the car to see it (original kept as .bak)')
  else
    note = 'could not write the pose file'
  end
end

--------------------------------------------------------------- car space

local function axesOf(car)
  return math.cross(car.up, car.look), car.up, car.look
end

local function toWorld(car, p)
  local sx, sy, sz = axesOf(car)
  return car.position + sx * p.x + sy * p.y + sz * p.z
end

local function dirToWorld(car, d)
  local sx, sy, sz = axesOf(car)
  return sx * d.x + sy * d.y + sz * d.z
end

--- Where a bone sits, in the car's own space.
local function bonePos(i)
  local m = accumulated(i)
  return vec3(m[13], m[14], m[15])
end

------------------------------------------------------------------ drawing

render.on('main.root.transparent', function()
  if bones == nil or #bones == 0 then return end
  local car = ac.getCar(0)
  if car == nil then return end

  local function drawBone(i)
    local at = toWorld(car, bonePos(i))

    if i == selected then
      render.debugSphere(at, MARKER * 1.6, rgbm(0.29, 0.62, 0.87, 1))
      for a = 1, 3 do
        local tip = at + dirToWorld(car, AXES[a].unit) * HANDLE
        local lit = (hovered == AXES[a].key or (drag and drag.axis == AXES[a].key))
        render.debugArrow(at, tip, lit and 0.035 or 0.02, AXES[a].colour)
        render.debugSphere(tip, lit and GRAB * 1.3 or GRAB * 0.9, AXES[a].colour)
      end
    else
      render.debugSphere(at, MARKER, rgbm(1, 0.7, 0.25, 0.75))
    end

    -- a line back to the parent, so the skeleton reads as a skeleton
    local p = bones[i].parent
    if p > 0 then
      render.debugLine(at, toWorld(car, bonePos(p)), rgbm(1, 1, 1, 0.16))
    end
  end

  local drawnSelected = false

  for n = 1, #shown do
    local i = shown[n]
    drawnSelected = drawnSelected or (i == selected)
    drawBone(i)
  end

  -- THE SELECTED BONE IS ALWAYS DRAWN, even when the clutter filter hides it. update() reads
  -- `selected` and not `shown`, so a finger bone picked with "Show every bone" ticked and then
  -- hidden again kept three grabbable handles floating invisibly in the cockpit.
  if selected > 0 and not drawnSelected then
    drawBone(selected)
  end
end)

-------------------------------------------------------------- interaction

local function unitOf(key)
  for i = 1, 3 do
    if AXES[i].key == key then return AXES[i].unit end
  end
  return vec3(0, 0, 0)
end

local function alongAxis(origin, axis, rayPos, rayDir)
  local w = origin - rayPos
  local b = math.dot(axis, rayDir)
  local denom = 1 - b * b
  -- REFUSE AN AXIS POINTING NEARLY AT THE CAMERA. At 1e-4 this only gave up within about
  -- a degree of edge-on, and just short of that the projection is so sensitive that a few
  -- pixels of mouse movement throw the thing metres - which reads as "the handle went the
  -- wrong way". 0.05 is roughly 13 degrees, and a gizmo you cannot grab edge-on is the
  -- normal, expected behaviour: turn the camera a little and it works.
  if math.abs(denom) < 0.05 then return nil end
  return (b * math.dot(rayDir, w) - math.dot(axis, w)) / denom
end

--- The rotation part of a bone's PARENT chain, so a nudge along the car's X can be turned
--- into the bone's own frame. Rotations are orthonormal, so the inverse is the transpose.
local function parentRotationInverse(i)
  local p = bones[i].parent
  if p == 0 then return { 1, 0, 0, 0, 1, 0, 0, 0, 1 } end
  local m = accumulated(p)
  return { m[1], m[5], m[9], m[2], m[6], m[10], m[3], m[7], m[11] }
end

--- Place a bone at `start` (its local translation when the drag began) plus `amount`
--- metres along one of the CAR's axes.
---
--- ABSOLUTE, NOT INCREMENTAL, and that distinction is the whole bug this replaces. The
--- first version added a small delta each frame and then re-measured the grab point from
--- the bone's NEW position. That is a feedback loop: the delta is converted into the bone's
--- own frame through its parent chain, so any imprecision in that conversion came back as
--- a slightly wrong reference next frame, and on some bones it built up until the handle
--- pulled the opposite way. Measuring from a reference that never moves cannot do that.
local function placeAlong(i, axisKey, start, amount)
  local u = unitOf(axisKey)
  local inv = parentRotationInverse(i)
  local dx = u.x * amount
  local dy = u.y * amount
  local dz = u.z * amount

  local b = bones[i]
  b.m[13] = start[1] + inv[1] * dx + inv[2] * dy + inv[3] * dz
  b.m[14] = start[2] + inv[4] * dx + inv[5] * dy + inv[6] * dz
  b.m[15] = start[3] + inv[7] * dx + inv[8] * dy + inv[9] * dz
  applyLive(i)
  dirty = true
end

local function handleUnder(car, ray, i)
  local at = toWorld(car, bonePos(i))
  for a = 1, 3 do
    if ray:sphere(at + dirToWorld(car, AXES[a].unit) * HANDLE, GRAB * 1.7) > 0 then
      return AXES[a].key
    end
  end
  return nil
end

local function boneUnder(car, ray)
  local best, nearest = 0, 1e9
  for n = 1, #shown do
    local i = shown[n]
    local d = ray:sphere(toWorld(car, bonePos(i)), MARKER * 2.6)
    if d > 0 and d < nearest then best, nearest = i, d end
  end
  return best
end

function script.update(dt)
  if bones == nil or #bones == 0 then return end
  local car = ac.getCar(0)
  if car == nil then return end

  if ui.mouseBusy() then
    hovered = nil
    if not ui.mouseDown(ui.MouseButton.Left) then drag = nil end
    return
  end

  local ray = render.createMouseRay()

  if drag == nil and selected > 0 then
    hovered = handleUnder(car, ray, selected)
  end

  if ui.mouseClicked(ui.MouseButton.Left) then
    if hovered ~= nil and selected > 0 then
      local at = toWorld(car, bonePos(selected))
      local from = alongAxis(at, dirToWorld(car, unitOf(hovered)), ray.pos, ray.dir)
      if from ~= nil then
        local b = bones[selected]
        drag = { axis = hovered, at = from, origin = at,
                 start = { b.m[13], b.m[14], b.m[15] } }
      end
    else
      local hit = boneUnder(car, ray)
      if hit > 0 then selected = hit end
    end
  end

  if drag ~= nil and ui.mouseDown(ui.MouseButton.Left) and selected > 0 then
    -- measured against where the bone was when it was GRABBED, which does not move
    local now = alongAxis(drag.origin, dirToWorld(car, unitOf(drag.axis)),
                          ray.pos, ray.dir)
    if now ~= nil then
      placeAlong(selected, drag.axis, drag.start, now - drag.at)
    end
  end

  if ui.mouseReleased(ui.MouseButton.Left) then drag = nil end
end

------------------------------------------------------------------- window

function script.windowMain(dt)
  if bones == nil or carID ~= ac.getCarID(0) then load() end

  ui.text(tostring(carID))
  ui.textColored(note, dirty and rgbm(1, 0.75, 0.3, 1) or rgbm(0.6, 0.6, 0.62, 1))

  if bones ~= nil and #bones > 0 and liveCount == 0 then
    -- Better to say it than to let someone drag a marker and wonder why nothing moves.
    ui.textColored('no bones matched the loaded car - edits will only show after a reload',
      rgbm(1, 0.55, 0.35, 1))
  end

  if ui.checkbox('Show every bone', showAll) then
    showAll = not showAll
    rebuildShown()
  end

  ui.separator()

  ui.childWindow('bones', vec2(0, 220), function()
    for n = 1, #shown do
      local i = shown[n]
      local b = bones[i]
      local label = string.rep('  ', b.depth) .. b.name:gsub('^DRIVER:', '')
      if ui.selectable(label, i == selected) then
        selected = i
        drag = nil
      end
    end
  end)

  ui.separator()

  if selected > 0 then
    local b = bones[selected]
    ui.text(b.name:gsub('^DRIVER:', ''))
    ui.textColored(string.format('local  %+.3f %+.3f %+.3f', b.m[13], b.m[14], b.m[15]),
      rgbm(0.6, 0.6, 0.62, 1))
    local at = bonePos(selected)
    ui.textColored(string.format('in car %+.3f %+.3f %+.3f', at.x, at.y, at.z),
      rgbm(0.6, 0.6, 0.62, 1))

    if ui.button('Reset this bone') then
      bones[selected].m = copy(bones[selected].orig)
      applyLive(selected)
      dirty = true
    end
    ui.sameLine()
    if ui.button('Reset all') then
      for i = 1, #bones do bones[i].m = copy(bones[i].orig) end
      applyAllLive()
      dirty = true
    end
  else
    ui.textColored('nothing selected', rgbm(0.5, 0.5, 0.52, 1))
  end

  ui.separator()
  if ui.button(dirty and 'Save pose *' or 'Save pose') then save() end
  ui.sameLine()
  if ui.button('Reload from file') then bones = nil end

  ui.textWrapped('Click a bone, drag a coloured arrow to move it along that axis. '
    .. 'RIG_Center moves the whole driver. Saving rewrites driver_base_pos.knh and keeps '
    .. 'the original as .bak; reload the car to see the result.')
end
