// SPDX-License-Identifier: GPL-3.0-or-later
#include "loft/loft_map.h"
#include <cstdlib>
extern "C" {
#include "lua.h"
}
namespace xc::loft {
const ObjectBehavior& ObjectBehavior::of(const PlacedItem& item) {
    static const ObjectBehavior none;
    const auto* spec=findFurnitureSpec(item.catalogId);
    return spec?spec->behavior:none;
}

json::Value ObjectBehavior::snapshot(const std::vector<PlacedItem>& items,bool game) {
    auto state=json::Value::object(), list=json::Value::array();
    state.set("game",game);
    for(const auto& item:items) {
        if(!of(item).powered(item)) continue;
        // Only public identity and placement cross the wire, never a script or private UID.
        auto row=json::Value::object();
        row.set("item",item.catalogId);
        row.set("x",item.tx);
        row.set("y",item.ty);
        row.set("rot",item.rot);
        list.push(std::move(row));
    }
    state.set("powered",std::move(list));
    return state;
}

bool ObjectBehavior::synchronize(std::vector<PlacedItem>& items,bool& game,const json::Value& state) {
    if(!state["powered"].isArray() || !state["game"].isBool()) return false;
    const bool previous=game;
    game=state["game"].asBool();
    for(auto& item:items) {
        const auto* spec=findFurnitureSpec(item.catalogId);
        if(!spec || !spec->behavior.wall()) continue;
        bool on=false;
        for(const auto& r:state["powered"].items()) {
            if(r["item"].asString()==item.catalogId && r["x"].asInt(-1)==item.tx &&
               r["y"].asInt(-1)==item.ty && r["rot"].asInt(-1)==item.rot) {
                on=true;
                break;
            }
        }
        const bool changed=on!=spec->behavior.powered(item);
        item.usesLeft=on?1:0;
        if(changed || previous!=game)
            spec->behavior.dispatch(*spec,item,changed?(on?"power_on":"power_off"):"channel",{true,game});
    }
    return true;
}
bool ObjectBehavior::powered(const PlacedItem& item) const {
    return wall() && item.usesLeft > 0;
}
bool ObjectBehavior::setPower(PlacedItem& item, bool on, bool guest) const {
    if (!wall() || guest || powered(item)==on) return false;
    item.usesLeft=on ? 1 : 0;
    return true;
}
bool ObjectBehavior::switchChannel(bool& game, bool guest) const {
    if (!television() || guest) return false;
    game=!game;
    return true;
}
TvAction ObjectBehavior::confirm(const PlacedItem& item, const TvContext& ctx) const {
    if (!television() || (wall() && !powered(item))) return TvAction::None;
    if (ctx.guest)
        return powered(item) && !ctx.gameChannel ? TvAction::Watch : TvAction::None;
    if (!ctx.gameChannel) return TvAction::Broadcast;
    return ctx.console && ctx.cartridge ? TvAction::Play : TvAction::None;
}

namespace {
// One bounded text chunk per event, no standard libraries, userdata or retained globals.
struct Call {
    size_t bytes=0;
    const std::string& source;
    const char* event;
    bool guest, powered, game;
    ObjectAppearance result;
};
void* allocate(void* ud,void* ptr,size_t old,size_t size) {
    auto& bytes=static_cast<Call*>(ud)->bytes;
    if(!ptr) old=0;
    if(!size) { std::free(ptr); bytes-=old; return nullptr; }
    if(size>262144 || bytes-old+size>262144) return nullptr;
    auto out=std::realloc(ptr,size);
    if(out) bytes=bytes-old+size;
    return out;
}
int fail(lua_State* L,const char* message) {
    lua_pushstring(L,message);
    return lua_error(L);
}
void stop(lua_State* L,lua_Debug*) { fail(L,"Limite de instruções excedido"); }
int rgb(lua_State* L) {
    for(int i=1;i<=3;++i)
        if(!lua_isinteger(L,i) || lua_tointeger(L,i)<0 || lua_tointeger(L,i)>255)
            return fail(L,"rgb requer três inteiros de 0 a 255");
    lua_pushinteger(L,ui::rgba(lua_tointeger(L,1),lua_tointeger(L,2),lua_tointeger(L,3)));
    return 1;
}
const char* readChunk(lua_State*,void* ptr,size_t* size) {
    auto& src=*static_cast<const std::string**>(ptr);
    if(!src) return nullptr;
    *size=src->size();
    const auto* text=src->data();
    src=nullptr;
    return text;
}
int invoke(lua_State* L) {
    auto& c=*static_cast<Call*>(lua_touserdata(L,1));
    lua_pushstring(L,c.event); lua_setglobal(L,"event");
    lua_pushboolean(L,c.guest); lua_setglobal(L,"guest");
    lua_pushboolean(L,c.powered); lua_setglobal(L,"powered");
    lua_pushboolean(L,c.game); lua_setglobal(L,"game");
    lua_pushcfunction(L,rgb); lua_setglobal(L,"rgb");
    const auto* text=&c.source;
    if(lua_load(L,readChunk,&text,"@objeto.lua","t")!=LUA_OK) return lua_error(L);
    lua_sethook(L,stop,LUA_MASKCOUNT,20000);
    lua_call(L,0,1);
    if(lua_isnil(L,-1)) return 0;
    if(!lua_istable(L,-1)) return fail(L,"Retorne uma tabela de efeitos");
    auto& out=c.result;
    lua_pushnil(L);
    while(lua_next(L,2)) {
        if(lua_type(L,-2)!=LUA_TSTRING) return fail(L,"Campo inválido");
        const std::string_view k(lua_tostring(L,-2),lua_rawlen(L,-2));
        if(k=="strip" || k=="clock" || k=="equalizer" || k=="light") {
            if(!lua_isboolean(L,-1)) return fail(L,"Use true ou false");
            const bool v=lua_toboolean(L,-1);
            if(k=="strip") out.tv.strip=v;
            if(k=="clock") out.tv.clock=v;
            if(k=="equalizer") out.tv.equalizer=v;
            if(k=="light") {out.tv.ambient=v;out.light.enabled=v;}
        } else if(k=="speed" || k=="intensity") {
            const auto n=lua_tointeger(L,-1);
            if(!lua_isinteger(L,-1)||n<0||n>(k=="speed"?400:255))return fail(L,"Valor fora do intervalo");
            if(k=="speed")out.tv.speed=int(n);
            else {out.tv.intensity=int(n);out.light.tint=ui::withAlpha(out.light.tint,n);}
        } else if(k=="stripColor" || k=="lightColor" || k=="top" || k=="bottom" || k=="primary" || k=="secondary") {
            const auto n=lua_tointeger(L,-1);
            if(!lua_isinteger(L,-1) || n<0xff000000LL || n>0xffffffffLL)return fail(L,"Use rgb(r,g,b)");
            if(k=="stripColor") out.tv.stripColor=n;
            if(k=="top") out.tv.top=n;
            if(k=="bottom") out.tv.bottom=n;
            if(k=="primary") out.primary=n;
            if(k=="secondary") out.secondary=n;
            if(k=="lightColor") {out.tv.lightColor=n;out.light.tint=ui::withAlpha(n,ui::alphaOf(out.light.tint));}
        } else return fail(L,"Campo não permitido nos efeitos");
        lua_pop(L,1);
    }
    return 0;
}
}
std::string ObjectBehavior::dispatch(const FurnitureSpec& spec,PlacedItem& item,const char* event,TvContext ctx) const {
    item.appearance.reset();
    if(source.empty()) return {};
    if(source.size()>4096) return "O código excede 4096 bytes";
    Call call{0,source,event,ctx.guest,powered(item),ctx.gameChannel,
              {spec.tv,spec.light,item.primaryColor,item.secondaryColor}};
    lua_State* L=lua_newstate(allocate,&call);
    if(!L) return "Sem memória para Lua";
    lua_pushcfunction(L,invoke);
    lua_pushlightuserdata(L,&call);
    std::string error;
    if(lua_pcall(L,1,0,0)!=LUA_OK) {
        const auto* msg=lua_type(L,-1)==LUA_TSTRING?lua_tostring(L,-1):nullptr;
        error=msg?msg:"Erro no script";
    } else item.appearance=std::make_shared<ObjectAppearance>(call.result);
    lua_close(L);
    return error;
}
}
