--[[
  acTweaker Flames - place a car's exhaust flames on the car itself.

  The exporter guesses flame positions from Automation's exhaust path, and a guess is worth
  correcting by hand. Doing that by typing coordinates and re-exporting to see where they
  landed is the workflow this replaces.

  RUN IT IN A PRACTICE SESSION, not a showroom. Content Manager's "Custom Showroom" is CM's
  own renderer rather than Assetto Corsa, so it has no AC apps at all. In Practice the app
  sidebar is on the right screen edge and F7 gives a free camera to fly around the car with.

  HANDLES, NOT FREE DRAGGING. The first version let you drag a marker anywhere the cursor
  hit bodywork, which is imprecise in exactly the way that matters: you cannot nudge a tip
  ten millimetres left without also moving it in two other axes. Each flame now has three
  axis handles and a direction handle, and a drag moves along that one axis alone.

  INTERACTION LIVES IN script.update, NOT IN THE WINDOW. Raycasting from inside
  script.windowMain means doing it midway through building an ImGui window, and anything
  that throws in there leaves the window half-built - which is what "the UI breaks" was.

  WHAT IT WRITES: data/flames.ini for the car currently loaded, and nothing else. Keys it
  does not understand are written back untouched. Sections are renumbered on save because
  AC stops reading at the first missing [FLAME_n].

  Changes need a car reload to affect the actual flames; the markers update live.
]]

local MARKER = 0.055          -- radius of the marker sphere, metres
local HANDLE = 0.26           -- how far a handle sits from the flame, metres
local GRAB = 0.05             -- how close the cursor must come to grab one
local ARROW = 1.0             -- length of the direction stalk, metres

local header, flames = nil, nil
local carID, note = nil, ''
local selected = 0
local dirty = false

--- What is being dragged: nil, or {axis = vec3 in car space, start = vec3, at = number}
local drag = nil
local hovered = nil           -- 'x' | 'y' | 'z' | 'dir' | nil

local hitPos = vec3()

--- The unit vector is stored rather than built by indexing a vec3 with a string key:
--- vec3 is an FFI struct, and relying on v['x'] working the same as v.x on one is the kind
--- of assumption that is fine until it is not.
local AXES = {
  { key = 'x', unit = vec3(1, 0, 0), colour = rgbm(0.90, 0.35, 0.35, 1) },
  { key = 'y', unit = vec3(0, 1, 0), colour = rgbm(0.45, 0.85, 0.45, 1) },
  { key = 'z', unit = vec3(0, 0, 1), colour = rgbm(0.40, 0.60, 0.95, 1) },
}

local function unitOf(key)
  for i = 1, 3 do
    if AXES[i].key == key then return AXES[i].unit end
  end
  return vec3(0, 0, 0)
end

----------------------------------------------------------------- the file

local function triple(text)
  local a, b, c = text:match('^%s*([^,]+),([^,]+),([^,]+)%s*$')
  if a == nil then return nil end
  local x, y, z = tonumber(a), tonumber(b), tonumber(c)
  if x == nil or y == nil or z == nil then return nil end
  return vec3(x, y, z)
end

local function carFolder()
  return ac.getFolder(ac.FolderID.ContentCars) .. '/' .. ac.getCarID(0)
end

local function extraGet(f, key, fallback)
  for i = 1, #f.extra do
    if f.extra[i][1] == key then return f.extra[i][2] end
  end
  return fallback
end

local function extraSet(f, key, value)
  for i = 1, #f.extra do
    if f.extra[i][1] == key then f.extra[i][2] = value return end
  end
  f.extra[#f.extra + 1] = { key, value }
end

--- The [HEADER] AC expects, as a fresh table each time so nothing shares state.
--- These are the keys the exporter itself writes, so a file built here reads like an
--- exported one.
local function defaultHeader()
  return { {'EDIT_MODE', '0'}, {'INTENSITY', '70'}, {'EDIT_BIG', '0'},
           {'EDIT_STATE', '4'}, {'BURN_FUEL_MULT', '10'}, {'FLASH_THRESHOLD', '7'} }
end

local function load()
  carID = ac.getCarID(0)
  header, flames, selected, dirty, drag = {}, {}, 0, false, nil

  local path = carFolder() .. '/data/flames.ini'

  if not io.exists(path) then
    -- A packed car keeps its data in data.acd, out of reach. Say so: an unreadable car and
    -- a car with no flames look identical otherwise.
    note = io.exists(carFolder() .. '/data.acd')
      and 'data is packed in data.acd - unpack it to edit'
      or 'no data/flames.ini yet - Add will create one'
    -- THE DEFAULTS BELONG ON THIS PATH TOO. They used to be filled in only after a file had
    -- been parsed, so the one case that actually needs them - no flames.ini at all, Add,
    -- Save - wrote an EMPTY [HEADER] and left AC with no INTENSITY or BURN_FUEL_MULT to read.
    header = defaultHeader()
    return
  end

  local text = io.load(path)
  if text == nil then note = 'could not read flames.ini' return end

  local section, current = nil, nil

  -- The stripped line goes in its own local rather than back into the loop variable. CSP
  -- runs LuaJIT, where assigning to it is fine, but newer Lua makes for-loop variables
  -- const - and that difference was the only thing stopping tools/test_apps.py compiling
  -- this file, which is worth more than the one saved local.
  for raw in text:gmatch('[^\r\n]+') do
    local line = raw:gsub(';.*', ''):match('^%s*(.-)%s*$')

    if line:match('^%[') then
      section = (line:match('^%[(.-)%]') or ''):upper()
      if section:match('^FLAME_') then
        current = { pos = vec3(0, 0, 0), dir = vec3(0, 0, -0.5), extra = {} }
        flames[#flames + 1] = current
      end
    elseif line ~= '' then
      local key, value = line:match('^([%w_]+)%s*=%s*(.*)$')
      if key ~= nil then
        key = key:upper()
        if section == 'HEADER' then
          header[#header + 1] = { key, value }
        elseif current ~= nil then
          if key == 'POSITION' then current.pos = triple(value) or current.pos
          elseif key == 'DIRECTION' then current.dir = triple(value) or current.dir
          else current.extra[#current.extra + 1] = { key, value } end
        end
      end
    end
  end

  if #header == 0 then
    header = defaultHeader()
  end

  note = string.format('%d flame%s', #flames, #flames == 1 and '' or 's')
  if #flames > 0 then selected = 1 end
end

local function save()
  local out = { '; Edited by acTweaker in game', '', '[HEADER]' }

  for i = 1, #header do
    out[#out + 1] = header[i][1] .. '=' .. header[i][2]
  end

  for i = 1, #flames do
    local f = flames[i]
    out[#out + 1] = ''
    out[#out + 1] = string.format('[FLAME_%d]', i - 1)
    out[#out + 1] = string.format('POSITION=%.4f,%.4f,%.4f', f.pos.x, f.pos.y, f.pos.z)
    out[#out + 1] = string.format('DIRECTION=%.4f,%.4f,%.4f', f.dir.x, f.dir.y, f.dir.z)
    for k = 1, #f.extra do
      out[#out + 1] = f.extra[k][1] .. '=' .. f.extra[k][2]
    end
  end

  if io.save(carFolder() .. '/data/flames.ini', table.concat(out, '\r\n') .. '\r\n') then
    dirty = false
    note = string.format('saved %d flame%s - reload the car to see it burn',
      #flames, #flames == 1 and '' or 's')
  else
    note = 'could not write flames.ini (read-only folder?)'
  end
end

--------------------------------------------------------------- car space

local function axesOf(car)
  local side = math.cross(car.up, car.look)
  return side, car.up, car.look
end

--- Flame positions are in the car's own space; car.position is that space's origin.
local function toWorld(car, p)
  local sx, sy, sz = axesOf(car)
  return car.position + sx * p.x + sy * p.y + sz * p.z
end

--- A car-space DIRECTION into world space: rotation only, no origin.
local function dirToWorld(car, d)
  local sx, sy, sz = axesOf(car)
  return sx * d.x + sy * d.y + sz * d.z
end

------------------------------------------------------------------ drawing

render.on('main.root.transparent', function()
  if flames == nil then return end
  local car = ac.getCar(0)
  if car == nil then return end

  for i = 1, #flames do
    local f = flames[i]
    local at = toWorld(car, f.pos)
    local on = (i == selected)
    local colour = on and rgbm(0.29, 0.62, 0.87, 1) or rgbm(1, 0.65, 0.2, 1)

    render.debugSphere(at, on and MARKER * 1.3 or MARKER, colour)
    render.debugText(at + vec3(0, 0.13, 0), tostring(i - 1), colour, 1.1)

    if not on then
      render.debugArrow(at, at + dirToWorld(car, f.dir) * ARROW, 0.03, colour)
    else
      -- the selected flame gets handles instead: one per axis, plus the direction tip
      for a = 1, 3 do
        local tip = at + dirToWorld(car, AXES[a].unit) * HANDLE
        local lit = (hovered == AXES[a].key or (drag and drag.key == AXES[a].key))
        render.debugArrow(at, tip, lit and 0.05 or 0.03, AXES[a].colour)
        render.debugSphere(tip, lit and GRAB * 1.2 or GRAB * 0.8, AXES[a].colour)
      end

      local aim = at + dirToWorld(car, f.dir) * ARROW
      local lit = (hovered == 'dir' or (drag and drag.key == 'dir'))
      render.debugArrow(at, aim, lit and 0.05 or 0.035, rgbm(1, 0.75, 0.25, 1))
      render.debugSphere(aim, lit and GRAB * 1.2 or GRAB * 0.8, rgbm(1, 0.75, 0.25, 1))
    end
  end
end)

-------------------------------------------------------------- interaction

--- Distance along `axis` from `origin` of the point nearest the ray. Both unit vectors.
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

--- Which handle of the selected flame the cursor is over.
local function handleUnder(car, ray, f)
  local at = toWorld(car, f.pos)

  for a = 1, 3 do
    if ray:sphere(at + dirToWorld(car, AXES[a].unit) * HANDLE, GRAB * 1.6) > 0 then
      return AXES[a].key
    end
  end

  if ray:sphere(at + dirToWorld(car, f.dir) * ARROW, GRAB * 1.6) > 0 then
    return 'dir'
  end
  return nil
end

local function markerUnder(car, ray)
  local best, nearest = 0, 1e9
  for i = 1, #flames do
    local d = ray:sphere(toWorld(car, flames[i].pos), MARKER * 2.4)
    if d > 0 and d < nearest then best, nearest = i, d end
  end
  return best
end

function script.update(dt)
  if flames == nil then return end

  local car = ac.getCar(0)
  if car == nil then return end

  -- ui.mouseBusy is true while a window owns the pointer, which is what stops a click on
  -- the app's own buttons from also grabbing a handle behind it.
  if ui.mouseBusy() then
    hovered = nil
    if not ui.mouseDown(ui.MouseButton.Left) then drag = nil end
    return
  end

  local ray = render.createMouseRay()
  local f = selected > 0 and flames[selected] or nil

  if drag == nil then
    hovered = f and handleUnder(car, ray, f) or nil
  end

  if ui.mouseClicked(ui.MouseButton.Left) then
    if hovered ~= nil and f ~= nil then
      local at = toWorld(car, f.pos)
      if hovered == 'dir' then
        drag = { key = 'dir' }
      else
        local world = dirToWorld(car, unitOf(hovered))
        local from = alongAxis(at, world, ray.pos, ray.dir)
        if from ~= nil then
          drag = { key = hovered, axis = hovered,
                   start = vec3(f.pos.x, f.pos.y, f.pos.z), at = from }
        end
      end
    else
      local hit = markerUnder(car, ray)
      if hit > 0 then selected = hit end
    end
  end

  if drag ~= nil and ui.mouseDown(ui.MouseButton.Left) and f ~= nil then
    if drag.key == 'dir' then
      -- aim: the tip follows the cursor on a sphere of radius ARROW around the flame
      local at = toWorld(car, f.pos)
      local to = ray:sphere(at, ARROW)
      if to > 0 then
        local point = ray.pos + ray.dir * to
        local d = point - at
        local sx, sy, sz = axesOf(car)
        local local_ = vec3(math.dot(d, sx), math.dot(d, sy), math.dot(d, sz))
        if local_:length() > 0.01 then
          f.dir = local_:normalize() * 0.5
          dirty = true
        end
      end
    else
      local axis = unitOf(drag.axis)
      local at = toWorld(car, vec3(drag.start.x, drag.start.y, drag.start.z))
      local now = alongAxis(at, dirToWorld(car, axis), ray.pos, ray.dir)
      if now ~= nil then
        local moved = now - drag.at
        f.pos = vec3(drag.start.x, drag.start.y, drag.start.z) + axis * moved
        dirty = true
      end
    end
  end

  if ui.mouseReleased(ui.MouseButton.Left) then drag = nil end
end

------------------------------------------------------------------- window

local function sizeRow(f, key, label, low, high)
  local value = tonumber(extraGet(f, key, '0')) or 0
  local changed = ui.slider('##' .. key, value, low, high, label .. '  %.3f')
  if changed ~= value then
    extraSet(f, key, string.format('%.3f', changed))
    dirty = true
  end
end

function script.windowMain(dt)
  if flames == nil or carID ~= ac.getCarID(0) then load() end

  ui.text(tostring(carID))
  ui.textColored(note, dirty and rgbm(1, 0.75, 0.3, 1) or rgbm(0.6, 0.6, 0.62, 1))
  ui.separator()

  for i = 1, #flames do
    local f = flames[i]
    if ui.selectable(string.format('%d   %+.2f %+.2f %+.2f',
                                   i - 1, f.pos.x, f.pos.y, f.pos.z), i == selected) then
      selected = i
      drag = nil
    end
  end

  if #flames == 0 then
    ui.textColored('none yet', rgbm(0.5, 0.5, 0.52, 1))
  end

  ui.separator()

  if ui.button('Add') then
    local from = selected > 0 and flames[selected] or nil
    flames[#flames + 1] = {
      pos = from and (from.pos + vec3(0, 0, -0.08)) or vec3(0, 0.3, -2),
      dir = from and vec3(from.dir.x, from.dir.y, from.dir.z) or vec3(0, 0, -0.5),
      extra = { {'VSIZE_START', '0.15'}, {'VSIZE_END', '0.05'}, {'LSIZE', '0.05'},
                {'IS_LEFT', '0'}, {'GROUP', '0'} },
    }
    selected = #flames
    dirty = true
  end

  ui.sameLine()
  if ui.button('Remove') and selected > 0 then
    table.remove(flames, selected)
    selected = math.min(selected, #flames)
    drag = nil
    dirty = true
  end

  ui.sameLine()
  if ui.button('Reload') then flames = nil end

  if selected > 0 and selected <= #flames then
    local f = flames[selected]
    ui.separator()
    ui.text('Size')
    sizeRow(f, 'VSIZE_START', 'root', 0.02, 0.60)
    sizeRow(f, 'VSIZE_END', 'tip', 0.01, 0.40)
    sizeRow(f, 'LSIZE', 'length', 0.01, 0.60)

    -- IS_LEFT is a flag rather than a number, and ui.checkbox reports the CLICK, not the
    -- new value - reading its return as the state is why the old checkbox never worked.
    local left = extraGet(f, 'IS_LEFT', '0') ~= '0'
    if ui.checkbox('IS_LEFT (engine bank, not which side it exits)', left) then
      extraSet(f, 'IS_LEFT', left and '0' or '1')
      dirty = true
    end
  end

  ui.separator()
  if ui.button(dirty and 'Save flames.ini *' or 'Save flames.ini') then save() end

  ui.textWrapped('Click a marker to select it, then drag one of its coloured arrows to '
    .. 'move along that axis, or the orange tip to aim it. Saving rewrites '
    .. 'data/flames.ini; reload the car to see the change in the flames themselves.')
end
