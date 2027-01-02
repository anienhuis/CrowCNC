"use strict";
// Run with node. Extract the actual dashboard parser without a panel or DOM.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const html = fs.readFileSync(__dirname + "/../../src/network/rotary_preview.h","utf8");
const parse = new Function(html.slice(html.indexOf("function rotaryParse"),html.indexOf("const el=id"))+";return rotaryParse")();
const start = "G21 G90 G54\nG0 Z17.7\nG0 X16 Y0 A0\n";
let handle = start;
for(let n=0;n<12;n++)
  handle += "G0 A"+n*30+"\nG0 X16\nG1 Z11.7\nX84\nG0 Z17.7\n";
handle += "G0 X8\nG1 Z11.7\nA690\nG0 Z17.7\nX92\nG1 Z11.7\nA1050\nG0 Z17.7\nM30";
const moves=parse(handle);
assert.equal(moves.length,66);
assert.equal(moves.filter(m=>m.mode && m.X!==m.x).length,12);
assert.equal(moves.filter(m=>m.A-m.a===30 && m.z===17.7).length,11);
assert.equal(moves.filter(m=>m.A-m.a===360 && m.z===11.7).length,2);
assert.equal(parse(start+"g1x48a-360 (helix) ;test")[0].A,-360);
for(const line of ["G20","G91","G2 X2","G92 A0","G55","Y1","G0 X1 X2","G53","G28","M30\nX1","G81","G1 B2","G1 A#1"])
  assert.throws(()=>parse(start+"G1 A30\n"+line));
assert.throws(()=>parse(start+"X24"));
assert.throws(()=>parse("G0 A30"));
console.log("Rotary preview checks passed");

const makeStock = new Function(html.slice(html.indexOf("function rotaryStock"),html.indexOf("const map=el"))+";return rotaryStock")();
function measure(path) {
  const stock=makeStock(100,12.7,1.5875,0,false,0,0,0);
  for(const m of path){
    m.samples=Math.ceil((Math.abs(m.X-m.x)+Math.abs(m.Z-m.z)+Math.abs(m.A-m.a)*Math.PI/180*12.7)/.18)||1;
    stock.sweep(m,0,1);
  }
  assert.equal(stock.warnings.size,0);
  const at=(x,j)=>stock.h[Math.round(x/stock.dx)*stock.M+j];
  for(let j=0;j<stock.M;j++){
    if(j%16===0)assert(Math.abs(at(50,j)-11.7)<.05);
    if(j%16===8)assert(Math.abs(at(50,j)-12.7)<.001);
    for(const x of [8,92])assert(Math.abs(at(x,j)-11.7)<.09);
  }
  stock.reset();
  assert(stock.h.every(h=>Math.abs(h-12.7)<.001));
  console.log(path.length+" moves: verified 12 flutes, lands, two rings and reset");
}
measure(moves);
for(const file of process.argv.slice(2))measure(parse(JSON.parse(fs.readFileSync(file,"utf8")).flat().join("\n")));
const square=makeStock(100,12.7,1.5875,0,true,0,10,6);
assert(Math.abs(square.h[24]-12.7*Math.SQRT2)<.001);
square.sweep({x:2,X:20,z:14,Z:14,a:0,A:0,mode:0,samples:25},0,1);
assert.equal(square.warnings.size,2);
