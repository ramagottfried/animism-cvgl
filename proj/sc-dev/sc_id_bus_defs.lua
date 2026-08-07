-- Global Registry of Persistent Node IDs
-- These must match `~id_bus_defs` in start_sc_server.scd -- nothing checks it.

local M = {
    -- Effects
    -- Effects (Only need ID for sending control messages)
    reverb = { id = 2000 },
    delay =  { id = 2001 },
    
    -- Send Channel Map (must match the `~sendIDs` order in start_sc_server.scd)
    -- Lua 1-based indexing: 1=Main, 2=Reverb, etc.
    send_map = {
        main = 1,
        reverb = 2,
        delay = 3,
        aux1 = 4,
        aux2 = 5
    },
    
    total_sends = 5
}

-- Mix Helper
-- Usage: id_defs.mix({main=1.0, reverb=0.5})
function M.mix(levels)
   local padded = {}
   -- Init with zeros
   for i = 1, M.total_sends do padded[i] = 0.0 end
   
   for name, level in pairs(levels) do
       local idx = M.send_map[name]
       if idx then
           padded[idx] = level
       else
           print("[sc_id_bus_defs] Warning: Unknown send channel '" .. name .. "'")
       end
   end
   
   return padded
end

return M
