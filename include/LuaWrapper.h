#pragma once

#ifdef WIN_VERSION
#include <cstdint>
#endif

#include <memory>
#include <vector>
#include <functional>
#include <string>
#include "lua.hpp"


class LuaWrapper
{
private:
    // NEW: Move the error handler here so the inline pcall can use it.
    static int pcall_error_handler(lua_State *L)
    {
        const char * msg = lua_tostring(L, -1);
        if (msg) {
            luaL_traceback(L, L, msg, 2); // Pushes a detailed traceback string onto the stack
        }
        return 1; // Return 1 to indicate there's an error string on the stack
    };

public:
    
    LuaWrapper()
    {
        L = lua_open();
        luaL_openlibs(L);
    }
    
    ~LuaWrapper()
    {
        lua_close(L);
    }

    /**
     * @brief Closes and re-opens the entire Lua state.
     * @warning This is a destructive operation. It will invalidate ALL existing
     * references (LUA_REGISTRYINDEX) held in C++ code. Use with extreme caution.
     */
    inline void reset()
    {
        lua_close(L);
        L = lua_open();
        luaL_openlibs(L);
    }
    
    int loadFile(const std::string& filename);
    inline int loadFile(const char* filename){
        std::string filestring(filename);
        return loadFile(filestring);
    }
    
    void evalString(const char* str);

    void callFunction(const char* fnName, int nargs = 0, int nreturns = 0 );
    inline void callFunction(std::string& fnName, int nargs = 0, int nreturns = 0 ){
        callFunction(fnName.c_str(), nargs, nreturns);
    }
    
    inline void clearStack(){ lua_settop(L, 0); }
    inline void garbageCollection(){ lua_gc(L, LUA_GCCOLLECT, 0); }

    
    std::string keyToAddr(int index);

    // assumes top of stack is table to bind metatable to
    void setMetatable(const char* tableName);
    inline void setMetatable(std::string& tableName){
        setMetatable(tableName.c_str());
    }

    void setErrorCallback( std::function<void(std::string&)> fn )
    {
        error_cb = fn;
    }
    
    void printstack(const char * tag = "");

    lua_State* ptr(){ return L; }
    
    void printError(const char *msg = nullptr);

    // --- High-Level API Wrappers ---

    inline void getGlobal(const char* name) { lua_getglobal(L, name); }
    inline void getField(const char* name, int tableIndex = -1) { lua_getfield(L, tableIndex, name); }

    inline void push(const char* s) { lua_pushstring(L, s); }
    inline void push(const std::string& s) { lua_pushstring(L, s.c_str()); }
    inline void push(double n) { lua_pushnumber(L, n); }
    inline void push(int n) { lua_pushinteger(L, n); }
    inline void push(bool b) { lua_pushboolean(L, b); }
    inline void pushNil() { lua_pushnil(L); }
    inline void pushValue(int index) { lua_pushvalue(L, index); }

    inline void setField(const char* name, int tableIndex = -2) { lua_setfield(L, tableIndex, name); }

    inline void pop(int n) { lua_pop(L, n); }

    inline bool isTable(int index = -1) { return lua_istable(L, index); }
    inline bool isFunction(int index = -1) { return lua_isfunction(L, index); }
    inline bool isString(int index = -1) { return lua_isstring(L, index); }
    inline bool isNumber(int index = -1) { return lua_isnumber(L, index); }
    inline bool isBoolean(int index = -1) { return lua_isboolean(L, index); }

    inline bool next(int tableIndex) { return lua_next(L, tableIndex) != 0; }

    inline std::string getString(int index = -1) { return lua_tostring(L, index); }
    inline int getInt(int index = -1) { return lua_tointeger(L, index); }
    inline double getDouble(int index = -1) { return lua_tonumber(L, index); }
    inline bool getBool(int index = -1) { return lua_toboolean(L, index); }

    std::optional<std::string> getTableString(const char* key, int tableIndex = -1);
    std::optional<bool> getTableBool(const char* key, int tableIndex = -1);
    std::optional<int> getTableInt(const char* key, int tableIndex = -1);
    std::optional<double> getTableDouble(const char* key, int tableIndex = -1);


    template <typename T>
    void tableAddVector(const char* key, const std::vector<T>& vec)
    {
        lua_pushstring(L, key);
        lua_createtable(L, vec.size(), 0);

        for(size_t i = 0; i < vec.size(); ++i)
        {
            push(static_cast<int>(i + 1)); // Push key (1-based index)

            // Use the existing push overloads
            if constexpr (std::is_arithmetic_v<T>) {
                push(static_cast<double>(vec[i]));
            } else if constexpr (std::is_same_v<T, std::string>) {
                push(vec[i]);
            }
            // ... add other types if needed

            lua_rawset(L, -3);
        }
        lua_rawset(L, -3);
    }

    template <typename T>
    inline void tableAddVector(const std::string& key, const std::vector<T>& vec){
        tableAddVector(key.c_str(), vec);
    }

    // Wraps lua_pcall and handles error printing automatically
    inline bool pcall(int nargs, int nresults) {
        // The error handler's index on the stack will be before the function and its arguments.
        int error_handler_index = lua_gettop(L) - nargs;

        // Push the error handler function onto the stack
        lua_pushcfunction(L, pcall_error_handler);

        // Move the error handler to the correct position
        lua_insert(L, error_handler_index);

        if (lua_pcall(L, nargs, nresults, error_handler_index) != 0) {
            printError("pcall failed"); // printError will now have the traceback on the stack
            lua_remove(L, error_handler_index); // Clean up error handler on failure
            return false;
        }

        // Remove the error handler function from the stack on success
        lua_remove(L, error_handler_index);
        return true;
    }

    // --- Registry Reference Management ---

    inline int createRef() { return luaL_ref(L, LUA_REGISTRYINDEX); }
    inline void unref(int ref) { if (ref != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, ref); }
    inline void getRef(int ref) { lua_rawgeti(L, LUA_REGISTRYINDEX, ref); }

    // --- Userdata Management ---
    inline void* newUserdata(size_t size) { return lua_newuserdata(L, size); }
    inline void getMetatable(const char* name) { luaL_getmetatable(L, name); }

    inline void setMetatableOnUserdata() { lua_setmetatable(L, -2); }
private:

    lua_State *L = NULL;
    void * parentRef = nullptr;
    std::function<void(std::string&)> error_cb = [](std::string& errStr){ printf("%s\n", errStr.c_str() ); };
  
    bool valid = true;
    

};

