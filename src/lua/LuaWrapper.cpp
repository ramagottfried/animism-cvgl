#include "lua/LuaWrapper.hpp"

#ifdef WIN_VERSION
#include <cstring>
#else
#include <string>
#endif


using namespace std;

// Expects the error string on top of the stack; call only after a failure. Removes it.
// `msg`, if given, replaces the default "lua error: " prefix.
void LuaWrapper::printError(const char *msg)
{
    std::string err = "lua error: ";
    if(msg)
        err = string(msg);
        
    err += lua_tostring(L, -1);
    
    error_cb(err);

    lua_remove(L, -1);
}

int LuaWrapper::loadFile(const string& filename)
{
    int iErr = luaL_loadfile(L, filename.c_str() );
    if( !iErr )
    {
        // runs the file's main chunk, which puts its functions in the global table
        iErr = lua_pcall (L, 0, LUA_MULTRET, 0);
        if( iErr ){
            std::string err = "error evaluating file  " + filename + "\n";
            printError(err.c_str());
        }
    }
    else
    {
        std::string err = "error loading file " + filename + "\n";
        printError(err.c_str());
    }

    return iErr;
}

void LuaWrapper::callFunction(const char* fnName, int nargs, int nreturns )
{
    // usage: args should be already on top of stack
    
    lua_pushstring (L, fnName );
    lua_gettable (L, LUA_GLOBALSINDEX);
    lua_insert(L, -1 - nargs);

    lua_pushcfunction( L, pcall_error_handler );
    lua_insert( L, -2 - nargs );
    
    if( lua_pcall (L, nargs, nreturns, -2 - nargs) != 0 )
    {
        printError();
    }

    // The return values stay on the stack; the caller calls clearStack() after reading them.
}

void LuaWrapper::evalString(const char* str)
{
    if( luaL_dostring(L, str) != 0 )
    {
        printError("lua string evaluation error: ");
    }
}


void LuaWrapper::setMetatable(const char* tableName)
{
    // assumes top of stack is table to bind metatable to
    lua_pushstring(L, tableName);
    lua_gettable(L, LUA_GLOBALSINDEX);
    lua_setmetatable(L, -2);
}

string LuaWrapper::keyToAddr(int index)
{
    string addr;
    switch( lua_type(L, index) )
    {
        case LUA_TNUMBER:
        {
            double f = lua_tonumber(L, index);
            if( f == (long)f )
                addr = "/" + to_string((long)f);
            else
            {
                addr = "/" + to_string(f);
                std::size_t found = addr.find_last_not_of("0");
                if (found!=std::string::npos)
                    addr.erase(found+1);
            }
                
        }
            break;
        case LUA_TSTRING:
        {
            addr = string( (const char *)lua_tostring(L, index) ); //note string memory is owned by lua
            if( !addr.starts_with("/") ){
                addr = "/" + addr;
            }
        }
            break;
        case LUA_TNIL:
            addr = "/~nil";
            break;
        default:
            addr = "/??";
            break;
    }
    return addr;
}

void LuaWrapper::printstack(const char * tag)
{
    int top=lua_gettop(L);
    printf("[%s stack ]:\t", tag);

      for (int i=1; i <= top; i++) {
        switch (lua_type(L, i)) {
          case LUA_TNUMBER:
            printf("%g (number) \t",lua_tonumber(L,i));
            break;
          case LUA_TSTRING:
            printf("%s (string)\t",lua_tostring(L,i));
            break;
          case LUA_TBOOLEAN:
            printf("%s\t", (lua_toboolean(L, i) ? "true" : "false"));
            break;
          case LUA_TNIL:
            printf("%s\t", "nil");
            break;
          case LUA_TTABLE:
              printf("table\t");
                break;
        case LUA_TFUNCTION:
                printf("function\t");
                  break;
        default:
            printf("?\t"); // lua_topointer(L,i))
            break;
        }
      }
    printf("\n");
}

std::optional<std::string> LuaWrapper::getTableString(const char* key, int tableIndex) {
    getField(key, tableIndex);
    if (isString()) {
        std::string val = getString();
        pop(1);
        return val;
    }
    pop(1); // pop nil or wrong type
    return std::nullopt;
}

std::optional<bool> LuaWrapper::getTableBool(const char* key, int tableIndex) {
    getField(key, tableIndex);
    if (isBoolean()) {
        bool val = getBool();
        pop(1);
        return val;
    }
    pop(1);
    return std::nullopt;
}

std::optional<int> LuaWrapper::getTableInt(const char* key, int tableIndex) {
    getField(key, tableIndex);
    if (isNumber()) {
        int val = getInt();
        pop(1);
        return val;
    }
    pop(1);
    return std::nullopt;
}

std::optional<double> LuaWrapper::getTableDouble(const char* key, int tableIndex) {
    getField(key, tableIndex);
    if (isNumber()) {
        double val = getDouble();
        pop(1);
        return val;
    }
    pop(1);
    return std::nullopt;
}
