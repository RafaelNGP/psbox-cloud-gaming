// SPDX-License-Identifier: GPL-3.0-or-later
// Run with node tools/loft_studio/test.mjs after rebuilding the WASI reactor.
import { readFile } from "node:fs/promises";
import assert from "node:assert/strict";
import { WASI } from "node:wasi";

const wasi = new WASI({version:"preview1"});
const module = await readFile(new URL("../../services/loft/loft_studio.wasm", import.meta.url));
const {instance} = await WebAssembly.instantiate(module, {wasi_snapshot_preview1:wasi.wasiImport});
wasi.initialize(instance);
const api = instance.exports;
function configure(lives) {
    const bytes = new TextEncoder().encode(JSON.stringify({
        version:1, name:"Test", price:100, lives,
        waves:[{columns:6, rows:3, moveEveryTicks:10, fireEveryTicks:72, pointsPerEnemy:100}]
    }));
    const ptr = api.configBuffer();
    new Uint8Array(api.memory.buffer, ptr, bytes.length).set(bytes);
    return api.configure(bytes.length);
}
assert.equal(configure(0), 0);
assert.equal(configure(5), 1);
api.resetRoom();
assert.ok(api.render(0, 1, 1, 1));
assert.equal(api.place(-1, 0, 0), 0);
assert.equal(api.place(4, 6, 0), 0);
assert.equal(api.tileX(), 12);
assert.equal(api.place(13, 5, 0), 1);
assert.equal(api.place(12, 5, 0), 1);
api.setTest(1);
assert.equal(api.place(13, 5, 0), 0);
for (let i = 0; i < 180 && !api.prompt(); i++) api.step(0,-1,0);
assert.equal(api.prompt(), 1);
api.interact();
assert.equal(api.prompt(), 4);
assert.equal(api.lives(), 5);
for (let i = 0; i < 60; i++) api.step(0,0,1);
assert.ok(api.score() > 0);
api.exitGame();
api.setTest(0);
assert.equal(api.prompt(), 0);
assert.ok(api.render(2, 0, 0, 0));
for (const [index, prompt] of [[0,1],[7,7],[8,8]]) {
    api.setTest(1);
    api.approach(index);
    assert.equal(api.prompt(), prompt);
    api.step(0,0,0);
    assert.equal(api.prompt(), prompt);
    api.setTest(0);
}

function jsonAt(ptr) {
    assert.ok(ptr);
    const bytes = new Uint8Array(api.memory.buffer, ptr);
    return JSON.parse(new TextDecoder().decode(bytes.subarray(0,bytes.indexOf(0))));
}
function scene(project, reference=false) {
    const bytes = new TextEncoder().encode(JSON.stringify(project));
    const ptr = api.configBuffer();
    new Uint8Array(api.memory.buffer,ptr,bytes.length).set(bytes);
    assert.ok(api.furnitureScene(bytes.length,reference), project.id);
}
function frame(light) {
    const ptr = api.render(2.25,0,0,light);
    return new Uint8Array(api.memory.buffer,ptr,800*512*4).slice();
}
const catalog=jsonAt(api.furnitureCatalogJson());
assert.equal(new Set(catalog.map(v=>v.id)).size,catalog.length);
let scenes=0, prices=0, swatches=0, layers=0;
const absent=[];
for (const [index, model] of catalog.entries()) {
    const images=jsonAt(api.furnitureLayers(index));
    if(!images.length) absent.push(model.id);
    layers+=images.length;
    for(let i=0;i<images.length;i++) assert.ok(api.furnitureImage(i,0));
    const copy=JSON.parse(JSON.stringify(model));
    scene(copy);
    assert.deepEqual(jsonAt(api.furnitureSpecJson()),model,model.id);
    for(let channel=1;channel<=model.colorChannels;channel++) {
        assert.equal(model.palette.length,16);
        for(const [,rgb] of [...model.palette,["custom",0xff1739be]]) {
            const variant={...copy,[channel===1?"primary":"secondary"]:rgb};
            scene(variant,true);
            const price=api.furniturePrice();
            const expectedPixels=frame(true);
            scene(variant);
            assert.equal(api.furniturePrice(),price);
            assert.ok(Buffer.from(frame(true)).equals(expectedPixels),model.id+" "+[channel,rgb].join("/"));
            prices++;
            if(rgb!==0xff1739be) swatches++;
        }
    }
    const compare=(p,light)=>{
        scene(p,true);
        const original=frame(light);
        scene(p);
        assert.ok(Buffer.from(frame(light)).equals(original),model.id+" rot "+p.rotation);
        scenes++;
    };
    for(let rotation=0;rotation<(model.rotatable?4:1);rotation++) {
        compare({...copy,rotation},true);
        for(let slot=0;slot<Math.max(1,model.seatCount);slot++)
            compare({...copy,rotation,slot,sit:true,on:true,primary:0xff1739be,secondary:0xff97ac23,context:true,closed:true,remaining:1},false);
    }
}
console.log({items:catalog.length,scenes,layers,swatches,prices,absent,colors:catalog.filter(x=>x.colorChannels).length,seats:catalog.filter(x=>x.seatCount).length});
const chair=catalog.find(v=>v.id==="chair_cafe");
scene({...chair,sit:true});
const before=frame(true);
chair.seats[0][0][0]+=20;
scene({...chair,sit:true});
assert.ok(!Buffer.from(frame(true)).equals(before));
const missing=[];
for(const [i,m] of catalog.entries()) {
    if(!m.colorChannels) continue;
    api.furnitureLayers(i);
    for (let channel=1;channel<=m.colorChannels;channel++) {
        const key=channel===1?"primary":"secondary";
        for(let rotation=0;rotation<(m.rotatable?4:1);rotation++) {
            scene({...m,rotation,[key]:0xff2819ee});
            const red=frame(true);
            scene({...m,rotation,[key]:0xff54ee31});
            if (Buffer.from(red).equals(frame(true))) missing.push([m.id,channel,rotation]);
        }
    }
}
assert.deepEqual(missing,[],"Every editable color channel must affect the render");
assert.deepEqual(absent,["tcg_booster_pack"]);
scene(chair);
api.startWalk();
for(let tick=0; tick<180 && !api.walkAction(false); tick++) api.step(0,-1,0);
assert.equal(api.walkAction(true),1);
assert.equal(api.walkAction(true),2);

// Screen and strip contribute in daylight. Room lighting only affects night.
for(const tv of catalog.filter(m=>m.wallTv)) {
    const shot=(effects,day=false,on=true,time=2.25)=>{
        scene({...tv,on,tv:{...tv.tv,...effects}});
        const ptr=api.render(time,0,0,day);
        return Buffer.from(new Uint8Array(api.memory.buffer,ptr,800*512*4));
    };
    const baseline=shot({});
    const legacy={...tv,on:true};
    delete legacy.tv;
    scene(legacy);
    assert.ok(baseline.equals(frame(false)));
    for(const effects of [{strip:false},{stripWidth:40},{stripHeight:300},{stripOffset:5},
        {stripOpacity:0},{stripColor:0xff5500ff},{led:false},{equalizer:false},{bars:4},
        {speed:200},{amplitude:10},{clock:false},{badge:false},{ambient:false},
        {lightColor:0xff0000ff},{radius:70},{intensity:20}]) {
        assert.ok(!baseline.equals(shot(effects)),tv.id+" "+JSON.stringify(effects));
        assert.ok(shot({},false,false).equals(shot(effects,false,false)));
    }
    assert.ok(shot({ambient:false},true).equals(shot({},true)));
    assert.ok(shot({speed:0,clock:false}).equals(shot({speed:0,clock:false},false,true,6)));
    assert.ok(shot({strip:false}).equals(shot({stripOpacity:0})));
    scene({...tv,on:true,tv:{...tv.tv,bars:23,strip:false}});
    assert.deepEqual(jsonAt(api.furnitureSpecJson()).tv,{...tv.tv,bars:23,strip:false});
    console.log("TV",tv.id,"OK");
}

// A TV identity unknown to the native catalog inherits its prototype's decisions.
const oled=catalog.find(m=>m.id==="tv_wall");
const custom={...oled,objectId:"tv_"+"a".repeat(32),on:true};
const error=()=>{
    const bytes=new Uint8Array(api.memory.buffer,api.scriptError());
    return new TextDecoder().decode(bytes.subarray(0,bytes.indexOf(0)));
};
scene(custom);
assert.equal(jsonAt(api.furnitureSpecJson()).id,custom.objectId);
assert.equal(api.tvProbe(false,false,false,false),1);
assert.equal(api.tvProbe(true,false,false,false),2);
assert.equal(api.tvProbe(true,true,true,true),0);
assert.equal(api.tvProbe(false,true,true,true),3);
assert.equal(api.tvProbe(false,true,true,false),0);
const original=frame(false);
scene({...custom,on:false});
assert.equal(api.tvProbe(true,false,true,true),0);
const lua='if guest and event=="watch" then return {lightColor=rgb(255,0,0),strip=false} end';
scene({...custom,lua,guest:true,testEvent:"watch"});
assert.equal(error(),"");
assert.ok(!Buffer.from(original).equals(frame(false)));
scene({...custom,lua,guest:false,testEvent:"broadcast"});
assert.ok(Buffer.from(original).equals(frame(false)));
for(const bad of ["while true do end","return {broadcast=true}","os.exit()","return {","local a={} for i=1,10 do a[i]=a end return {speed=8888}",'local t="1234" for i=1,19 do t=t..t end']) {
    scene({...custom,lua:bad,testEvent:"interact"});
    assert.ok(error(),bad);
    assert.equal(api.tvProbe(true,false,false,false),2);
}
scene({...custom,lua:"return {speed=200}",testEvent:"interact"});
assert.equal(error(),"");
console.log("Independent TV, host, guest, Lua limits OK");
