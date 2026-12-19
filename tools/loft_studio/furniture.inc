// SPDX-License-Identifier: GPL-3.0-or-later
// Furniture projects live in their own WASM instance. The native type dispatches
// rendering and special interactions, while the editable spec comes from JSON.
namespace xc::loft {
std::string studioSprite(const std::string&, int, bool&);
const ui::Image* studioOriginal(const std::string&);
bool studioEmissive(const std::string&);
namespace {
using J = json::Value;
FurnitureSpec draft;
bool editing = false;
J anchors;
std::string response;
std::string eventError;
std::map<std::string,ui::Image> overrides;
unsigned generation = 1;
std::vector<std::string> imageKeys;

// Keep serialization and validation in sync. Missing properties in earlier
// projects inherit the native TV defaults.
template<class Visitor> void visitTv(TvEffects& tv, Visitor visit) {
    visit("ambient",tv.ambient,0,1);
    visit("radius",tv.radius,1,512);
    visit("intensity",tv.intensity,0,255);
    visit("strip",tv.strip,0,1);
    visit("stripWidth",tv.stripWidth,1,100);
    visit("stripHeight",tv.stripHeight,50,500);
    visit("stripOffset",tv.stripOffset,-16,16);
    visit("stripOpacity",tv.stripOpacity,0,255);
    visit("led",tv.led,0,1);
    visit("equalizer",tv.equalizer,0,1);
    visit("clock",tv.clock,0,1);
    visit("badge",tv.badge,0,1);
    visit("speed",tv.speed,0,400);
    visit("bars",tv.bars,1,32);
    visit("amplitude",tv.amplitude,0,200);
    visit("lightColor",tv.lightColor,0xff000000,0xffffffff);
    visit("stripColor",tv.stripColor,0xff000000,0xffffffff);
    visit("ledColor",tv.ledColor,0xff000000,0xffffffff);
    visit("top",tv.top,0xff000000,0xffffffff);
    visit("bottom",tv.bottom,0xff000000,0xffffffff);
    visit("bar1",tv.bar1,0xff000000,0xffffffff);
    visit("bar2",tv.bar2,0xff000000,0xffffffff);
    visit("bar3",tv.bar3,0xff000000,0xffffffff);
}
J describe(const FurnitureSpec& s) {
    auto data = J::object();
#define FIELD(key) data.set(#key, s.key)
    FIELD(id); FIELD(name); FIELD(description); FIELD(w); FIELD(h);
    FIELD(collides); FIELD(interactive); FIELD(rotatable); FIELD(isSurface);
    FIELD(tabletop); FIELD(isMinigame); FIELD(seatCount); FIELD(price);
    FIELD(colorChannels); FIELD(colorLabel1); FIELD(colorLabel2);
#undef FIELD
    data.set("category",shopCategoryLabel(furnitureShopCategory(s)));
    data.set("placement",int(s.placement));
    data.set("defaultColor1",int64_t(s.defaultColor1));
    data.set("defaultColor2",int64_t(s.defaultColor2));
    data.set("emissive",studioEmissive(s.id));
    data.set("light",s.light.enabled);
    data.set("radius",s.light.radiusPx);
    data.set("tint",int64_t(s.light.tint));
    data.set("consumable",s.consumable.enabled);
    data.set("kind",s.consumable.kind);
    data.set("uses",s.consumable.maxUses);
    data.set("verb",s.consumable.verb);
    data.set("foodColor",int64_t(s.consumable.color));
    data.set("wallTv",s.behavior.wall());
    data.set("behavior",s.behavior.wall()?"television":s.behavior.television()?"combo":"furniture");
    data.set("lua",s.behavior.source);
    if (s.behavior.wall()) {
        auto params=J::object();
        auto tv=s.tv;
        visitTv(tv,[&](const char* key,auto value,int64_t,int64_t){
            if constexpr(std::is_same_v<decltype(value),bool>) params.set(key,value);
            else params.set(key,int64_t(value));
        });
        data.set("tv",params);
    }
    data.set("window",isWindowId(s.id));
    data.set("console",isConsolePropId(s.id));
    auto palette = J::array();
    if (s.colorChannels) for (const auto& sw : furniturePresetPaletteForItem(s.id))
        palette.push(J::Array{sw.name,int64_t(sw.color)});
    data.set("palette",palette);
    auto seats=J::array(), sprites=J::array();
    for(int r=0;r<4;r++) {
        auto row=J::array();
        for (int i=0;i<s.seatCount;i++) {
            auto pos=sofaSeatWorldPos({"copy",s.id,0,0,r},i);
            row.push(J::Array{pos.x,pos.y,int(pos.facing)});
        }
        seats.push(row);
        bool flip=false;
        auto key=studioSprite(s.id,r,flip);
        sprites.push(J::Array{key,flip});
    }
    data.set("seats",seats);
    data.set("sprites",sprites);
    return data;
}
bool readDraft(const J& d, FurnitureSpec& s) {
    auto bounded=[&](const char* k,int min,int max) {
        auto n=d[k].asInt(-1);
        return n>=min && n<=max && d[k].asNumber()==n;
    };
    if(!bounded("w",1,10)||!bounded("h",1,10)||!bounded("placement",0,3)||
       !bounded("price",0,100000)||!bounded("seatCount",0,8)||!bounded("colorChannels",0,2)||
       !bounded("radius",0,512)||!bounded("uses",0,1000)||!d["name"].isString()) return false;
    s={};
    s.id=d["id"].str(); s.name=d["name"].str(); s.description=d["description"].str();
    s.w=d["w"].asInt(); s.h=d["h"].asInt(); s.placement=PlacementType(d["placement"].asInt());
    s.price=d["price"].asInt(); s.seatCount=d["seatCount"].asInt();
    s.colorChannels=d["colorChannels"].asInt();
    s.colorLabel1=d["colorLabel1"].str(); s.colorLabel2=d["colorLabel2"].str();
    s.defaultColor1=d["defaultColor1"].asInt(); s.defaultColor2=d["defaultColor2"].asInt();
    s.collides=d["collides"].asBool(); s.rotatable=d["rotatable"].asBool();
    s.interactive=d["interactive"].asBool(); s.isSurface=d["isSurface"].asBool();
    s.tabletop=d["tabletop"].asBool(); s.isMinigame=d["isMinigame"].asBool();
    s.light={d["light"].asBool(),int(d["radius"].asInt()),ui::Color(d["tint"].asInt())};
    s.consumable={d["consumable"].asBool(),int(d["uses"].asInt()),d["kind"].str(),
                  ui::Color(d["foodColor"].asInt()),d["verb"].str()};
    const auto* prototype=findFurnitureSpec(s.id);
    if(!prototype) return false;
    s.behavior=prototype->behavior;
    if(d.has("lua")) {
        if(!d["lua"].isString() || d["lua"].asString().size()>4096) return false;
        s.behavior.source=d["lua"].str();
    }
    if(s.behavior.wall()) {
        // A copy inherits the complete TV interface. It can change its identity
        // and artwork, but cannot opt out of power, focus or guest permissions.
        s.interactive=true;
        s.placement=PlacementType::Window;
        if(d.has("objectId")) {
            const auto id=d["objectId"].str();
            if(id.size()!=35 || !id.starts_with("tv_") ||
               id.find_first_not_of("0123456789abcdef",3)!=std::string::npos) return false;
            s.behavior.sprite=s.id;
            s.id=id;
        }
    }
    if (s.behavior.wall() && d.has("tv")) {
        const auto& params=d["tv"];
        if(!params.isObject()) return false;
        bool valid=true;
        visitTv(s.tv,[&](const char* key,auto& value,int64_t low,int64_t high){
            if(!params.has(key)) return;
            const auto& input=params[key];
            if constexpr(std::is_same_v<decltype(value),bool&>) {
                valid &= input.isBool();
                value=input.asBool();
            } else {
                const auto n=input.asInt();
                if(!input.isNumber() || input.asNumber()!=n || n<low || n>high) valid=false;
                else value=n;
            }
        });
        if(!valid) return false;
    }
    return true;
}
}

const FurnitureSpec* studioSpec(const std::string& id) {
    return editing && id==draft.id ? &draft : nullptr;
}
bool studioSeat(const PlacedItem& item,int slot,SeatWorldPos& pos) {
    if(!studioSpec(item.catalogId)) return false;
    const auto& p=anchors[item.rot][slot];
    if(p.size()!=3) return false;
    pos.x=item.tx*32+std::clamp(p[0].asNumber(),-512.,512.);
    pos.y=item.ty*32+std::clamp(p[1].asNumber(),-512.,512.);
    pos.facing=Facing(std::clamp<int64_t>(p[2].asInt(),0,3));
    return true;
}
void studioSeatOffset(const PlacedItem& item,int& x,int& y) {
    if (!studioSpec(item.catalogId)) return;
    const auto edited=sofaSeatWorldPos(item,0);
    editing=false;
    const auto origin=sofaSeatWorldPos(item,0);
    editing=true;
    x+=int(std::round(edited.x-origin.x));
    y+=int(std::round(edited.y-origin.y));
}
unsigned studioArtVersion() {return generation;}
const ui::Image* studioImage(const std::string& key) {
    if(!editing) return nullptr;
    auto it=overrides.find(key);
    return it==overrides.end()?nullptr:&it->second;
}
EXPORT(furnitureCatalogJson) const char* furnitureCatalogJson() {
    editing=false;
    auto all=J::array();
    for(const auto& spec:furnitureCatalog()) all.push(describe(spec));
    response=all.dump();
    return response.c_str();
}
EXPORT(furnitureLayers) const char* furnitureLayers(int index) {
    if(index<0 || index>=int(furnitureCatalog().size())) return nullptr;
    editing=false; ++generation; overrides.clear(); imageKeys.clear();
    const auto& spec=furnitureCatalog()[index];
    auto layers=J::array();
    auto add=[&](std::string key) {
        if(std::find(imageKeys.begin(),imageKeys.end(),key)!=imageKeys.end()) return;
        if(auto* image=studioOriginal(key)) {
            imageKeys.push_back(key);
            layers.push(J::Array{key,image->w,image->h});
        }
    };
    for(int r=0;r<4;r++) {
        bool flip=false;
        auto key=studioSprite(spec.id,r,flip);
        add(key);add(key+"_mask1");add(key+"_mask2");add(key+"_fg");add(key+"_fg_mask1");add(key+"_fg_mask2");
    }
    if(spec.consumable.kind=="food")
        for(int i=1;i<=spec.consumable.maxUses;i++) add(spec.id+"_"+std::to_string(i));
    response=layers.dump();
    return response.c_str();
}
EXPORT(furnitureImage) uint32_t* furnitureImage(int i,int mode) {
    if(i<0 || i>=int(imageKeys.size())) return nullptr;
    const auto& key=imageKeys[i];
    editing=false;
    auto* original=studioOriginal(key);
    if(!original) return nullptr;
    ++generation;
    if(mode==0) overrides.erase(key);
    auto& img=overrides[key];
    img=*original;
    if(mode==1) img.opaque=false;
    return img.px.data();
}
EXPORT(furnitureSpecJson) const char* furnitureSpecJson() {
    if(!editing) return nullptr;
    response=describe(draft).dump();
    return response.c_str();
}
EXPORT(furniturePrice) int furniturePrice() {
    return furnitureCustomColorPrice(*findFurnitureSpec(current().catalogId),
                                    current().primaryColor,current().secondaryColor);
}
EXPORT(furnitureScene) bool furnitureScene(int length,bool reference) {
    if(length<=0 || length>int(sizeof(config))) return false;
    const auto input=json::parse(std::string_view(config,length));
    if(!input) return false;
    const auto& d=*input;
    editing=false;
    auto id=d["id"].str();
    const auto* base=findFurnitureSpec(id);
    if(!base || id.starts_with("cab_")) return false;
    if(!reference) {
        if(!readDraft(d,draft)) return false;
        editing=true;
        id=draft.id;
        anchors=d["seats"];
    }
    if(!overrides.empty()) ++generation;
    const auto& spec=reference?*base:draft;
    const int rot=spec.rotatable ? int(d["rotation"].asInt()&3) : 0;
    const auto [w,h]=rotatedItemDims(id,rot);
    auto& list=room.placedItems();
    selected=0; testing=true;
    const int x=(25-w)/2,y=spec.placement==PlacementType::Window?1:std::max(3,7-h/2);
    PlacedItem item{"copy",id,x,y,rot};
    item.primaryColor=spec.colorChannels>0?d["primary"].asInt():0;
    item.secondaryColor=spec.colorChannels>1?d["secondary"].asInt():0;
    if(spec.consumable.enabled)
        item.usesLeft=std::clamp<int64_t>(d["remaining"].asInt(spec.consumable.maxUses),0,spec.consumable.maxUses);
    if(spec.behavior.wall()) item.usesLeft=d["on"].asBool()?1:0;
    item.closed=d["closed"].asBool();
    room.roomStyle().windowDecor=d["blinds"].asBool()?"blinds":"curtains";
    list={item};
    if(d["context"].asBool()) {
        if(spec.tabletop) {
            const bool rack=isConsolePropId(id);
            list[0].onSurface=true; list[0].parentUid="support";
            list[0].inRackConsoleSlot=rack;
            list.push_back({"support",rack?"tv_rack":"table_wood",x-(rack?2:isCardGameId(id)?0:1),y});
        } else if(id=="tv_rack") {
            list.push_back({"test","console_snes",x+1,y,0,true,"copy"});
            list.back().inRackConsoleSlot=true;
        } else if(spec.isSurface) list.push_back({"test","plant",x+w/2,y,0,true,"copy"});
        else if(isSingleSeatId(id)) list.push_back({"test","table_wood",x-1,y-2});
    }
    avatar.clearConsumable();
    avatar.resetPosition(16*32,10*32);
    if(spec.seatCount && d["sit"].asBool()) {
        auto p=sofaSeatWorldPos(item,int(d["slot"].asInt()));
        avatar.resetPosition(p.x,p.y);
        avatar.sitOnSofa(item);
    } else if(spec.consumable.enabled && d["hold"].asBool()) {
        avatar.resetPosition((x+2.5f)*32,(y+1.5f)*32,Facing::Down);
        avatar.tryHoldConsumable(id,spec.consumable.kind,spec.consumable.color);
    }
    eventError.clear();
    if(editing && d["testEvent"].isString()) {
        const auto event=d["testEvent"].str();
        if(event=="interact" || event=="power_on" || event=="power_off" || event=="broadcast" ||
           event=="watch" || event=="play" || event=="channel")
            eventError=spec.behavior.dispatch(spec,current(),event.c_str(),
                {d["guest"].asBool(),d["game"].asBool()});
    }
    room.rebuildColliders();
    return true;
}
} // namespace xc::loft

namespace xc::loft {
EXPORT(scriptError) const char* scriptError() {return eventError.c_str();}
// Simulate the real public snapshot round trip; no sockets or cloud session.
EXPORT(tvProbe) int tvProbe(bool guest,bool game,bool console,bool cartridge) {
    auto& item=current();
    const auto& behavior=ObjectBehavior::of(item);
    if(!behavior.wall()) return -1;
    const auto packet=ObjectBehavior::snapshot(room.placedItems(),game);
    std::vector<PlacedItem> remote{item};
    remote.front().uid="public-copy";
    remote.front().usesLeft=0;
    bool channel=false;
    if(!ObjectBehavior::synchronize(remote,channel,packet)) return -1;
    if(behavior.powered(item)!=behavior.powered(remote.front()) || channel!=game) return -1;
    return int(behavior.confirm(guest?remote.front():item,{guest,channel,console,cartridge}));
}
static bool previewLight;
EXPORT(startWalk) void startWalk() {
    previewLight=draft.light.enabled;
    avatar.clearConsumable();
    spawn();
}
// Local actions only. External services and minigame sessions are not launched.
EXPORT(walkAction) int walkAction(bool execute) {
    if(avatar.isSitting()) {
        if(execute) avatar.standUp();
        return 2;
    }
    auto* target=avatar.checkInteraction(room,false);
    if(!target || target->uid!="copy") return 0;
    auto& item=current();
    const auto& spec=*findFurnitureSpec(item.catalogId);
    if(spec.interactive && spec.seatCount) {
        if(execute) avatar.sitOnSofa(item);
        return 1;
    }
    if(execute && !spec.behavior.wall())
        eventError=spec.behavior.dispatch(spec,item,"interact");
    if(spec.behavior.wall()) {
        if(execute) {
            spec.behavior.setPower(item,!spec.behavior.powered(item),false);
            eventError=spec.behavior.dispatch(spec,item,item.usesLeft?"power_on":"power_off");
        }
        return 3;
    }
    if(spec.interactive && isWindowId(item.catalogId)) {
        if(execute) item.closed=!item.closed;
        return 4;
    }
    if(spec.consumable.enabled && item.usesLeft>0) {
        if(execute) {
            avatar.clearConsumable();
            if(avatar.tryHoldConsumable(item.catalogId,spec.consumable.kind,spec.consumable.color))
                --item.usesLeft;
        }
        return 5;
    }
    if(previewLight && !isWallTvId(item.catalogId)) {
        if(execute) draft.light.enabled=!draft.light.enabled;
        return 6;
    }
    return spec.interactive?7:0;
}
} // namespace xc::loft
