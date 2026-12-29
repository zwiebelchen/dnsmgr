"use strict";
const vm=require("vm"),fs=require("fs"),assert=require("assert");
const core=require("../ice2k-wac/core.js");
class Node {
    constructor(tag,attrs,kids){this.tag=tag;this.attrs=attrs||{};this.kids=kids.flat(4);}
}
const h=(tag,attrs,...kids)=>new Node(tag,attrs,kids);
let panel=null;
const ui={h,put:(e,k)=>e.kids.push(...[k].flat(4)),fill:(e,...k)=>{e.kids=k.flat(4);},message:e=>e.message,
    panel:o=>{panel=o;return Promise.resolve(false);}};
const tools=[],window={};
vm.runInNewContext(fs.readFileSync(require.resolve("../ice2k-wac/ha.js"),"utf8"),{ui,tools,core,Node,window});
const settle=()=>new Promise(r=>setImmediate(r));
const find=(e,label)=>{for(const x of [e].flat(4)){if(x instanceof Node){if(x.tag==="button"&&x.kids.includes(label))return x;const y=find(x.kids,label);if(y)return y;}}};
const records=[];
const c={cluster:{quorate:true,stonith_enabled:true,quorum_policy_safe:true,maintenance:false,
    nodes:[{name:"a",online:true,standby:false,unclean:false,maintenance:false},{name:"b",online:true,standby:false,unclean:false,maintenance:false}],
    fence_devices:["ipmi"],resources:[{id:"ipmi",active:true,failed:false}],simple:{},constraints:[]}};
let alive=true;
const S={label:"remote-server",host:"remote-server",alive:()=>alive,busy:p=>p,reload:()=>{},run:(args,options)=>{
    records.push({host:S.host,args,options});return Promise.resolve(JSON.stringify({ok:true,result:c}));
}};
(async()=>{
    assert.deepStrictEqual(tools.map(t=>t.id),["cluster","containers","remoteapp"]);
    assert.equal(typeof window.haViews.smb,"function");assert.equal(typeof window.haViews.drbd,"function");
    const page=tools[0].open(S);await settle();
    const b=find(page,"Standby");assert(b);assert(!b.attrs.disabled);
    b.attrs.onclick();assert(panel);assert(panel.text.includes("remote-server"));
    await assert.rejects(async()=>panel.run({confirm:"wrong",checks:true}));assert.equal(records.length,1);
    await panel.run({confirm:"a",checks:true});assert.equal(records.length,2);
    assert.equal(records[1].host,"remote-server");assert.equal(records[1].options.admin,true);
    assert.deepStrictEqual(JSON.parse(records[1].options.input),{action:"standby",data:{node:"a",fencing_tested:true}});
    alive=false;
    await assert.rejects(async()=>panel.run({confirm:"a",checks:true}));assert.equal(records.length,2);
    console.log("HA UI: fixed worker, remote host, authorization, confirmation and stale-view guard OK");
})().catch(e=>{console.error(e);process.exit(1);});
