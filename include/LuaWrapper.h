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
    /*
    void bndl2table(long len, char *ptr);
    inline void bndl2table(t_osc_bndl_s *bndl){
        bndl2table( osc_bundle_s_getLen(bndl), osc_bundle_s_getPtr(bndl) );
    }
     void valToMsg(int index, t_osc_msg_u* msg);
     
     // assumes table is top of stack >>
     t_osc_bundle_u *table2bundle(bool poptable = true);
    */
    
    std::string keyToAddr(int index);
   
    
    template <typename T>
    void tableAddVector(const char* key, std::vector<T> vec);
    
    template <typename T>
    inline void tableAddVector(std::string key, std::vector<T> vec){
        tableAddVector(key.c_str(), vec);
    }
    
    // assumes top of stack is table to bind metatable to
    void setMetatable(const char* tableName);
    inline void setMetatable(std::string tableName){
        setMetatable(tableName.c_str());
    }

    void setErrorCallback( std::function<void(std::string&)> fn )
    {
        error_cb = fn;
    }
    
    void printstack(const char * tag = "");

    lua_State* ptr(){ return L; }
    
    void printError(const char *msg = nullptr);
   

    std::string getSerializedString();
    void serializeIntoBuffer(char *ptr, size_t size, bool poptable = true );
    int32_t serializeItem(char *ptr, char *ttptr, int index);

    int32_t getSerializedSizeInBytes(bool inList = false);
    int32_t getElementSizeInBytes(int index, bool inList = false);
    int32_t serializeValueForKey( char *buf, size_t remaining_size, const char * address, int index  );

    void inputOSC( long len, char * ptr );

    // --- New High-Level API Wrappers ---

    inline void getGlobal(const char* name) { lua_getglobal(L, name); }
    inline void getField(const char* name, int tableIndex = -1) { lua_getfield(L, tableIndex, name); }

    inline void push(const std::string& s) { lua_pushstring(L, s.c_str()); }
    inline void push(double n) { lua_pushnumber(L, n); }
    inline void push(int n) { lua_pushinteger(L, n); }
    inline void pushValue(int index) { lua_pushvalue(L, index); }

    inline void setField(const char* name, int tableIndex = -2) { lua_setfield(L, tableIndex, name); }

    inline void pop(int n) { lua_pop(L, n); }

    inline bool isTable(int index = -1) { return lua_istable(L, index); }
    inline bool isFunction(int index = -1) { return lua_isfunction(L, index); }

    inline std::string getString(int index = -1) { return lua_tostring(L, index); }

    // Wraps lua_pcall and handles error printing automatically
    inline bool pcall(int nargs, int nresults) {
        if (lua_pcall(L, nargs, nresults, 0) != 0) {
            printError("pcall failed");
            return false;
        }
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

