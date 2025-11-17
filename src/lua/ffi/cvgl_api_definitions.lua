-- This script defines the high-level, object-oriented Lua API
-- for the AnalysisData C++ data structure using the LuaJIT FFI.
print("--- CVGL Lua API definitions loading... ---")

local ffi = require("ffi")

----------------------------------------------------------------------
-- 1. Define the C++ Data Structures for the FFI
----------------------------------------------------------------------
ffi.cdef[[
    /*
     We declare the layout of the AnalysisData struct so LuaJIT
     knows how to read its memory directly.
    */
    typedef struct {
        int ncontours;
        double* contour_area;
        double* center_x;
        // ... add any other arrays you want to access here
    } AnalysisData;
]]

----------------------------------------------------------------------
-- 2. Create the Object-Oriented API for AnalysisData
----------------------------------------------------------------------
local AnalysisData_mt = {}
AnalysisData_mt.__index = AnalysisData_mt

function AnalysisData_mt:get_num_contours()
    return self.ncontours
end

function AnalysisData_mt:get_contour_area(i)
    -- Handle 1-based to 0-based index conversion here in Lua.
    if i > 0 and i <= self.ncontours then
        return self.contour_area[i - 1]
    end
    return 0.0
end

function AnalysisData_mt:get_center_x(i)
    if i > 0 and i <= self.ncontours then
        return self.center_x[i - 1]
    end
    return 0.0
end

----------------------------------------------------------------------
-- 3. Register the AnalysisData API with the FFI
----------------------------------------------------------------------
-- Tell the FFI that whenever it sees a C pointer of type "AnalysisData*",
-- it should attach our metatable to it, turning it into a full object.
ffi.metatype("AnalysisData", AnalysisData_mt)

print("CVGL Lua API definitions loaded.")
