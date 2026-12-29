-- snapshot every 20 emulated seconds, quit after 100 s
local n = 0
emu.register_frame_done(function()
  n = n + 1
  if n % 1200 == 0 then manager.machine.video:snapshot() end
  if n >= 6000 then manager.machine:exit() end
end)
