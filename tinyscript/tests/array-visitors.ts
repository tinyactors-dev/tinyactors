function project(value, index, list) {
    this.seen = this.seen + String(index);
    return list === this.source ? value * this.factor : -1;
}

function override(a,b,c) { return this[0] + a + b + c; }
function replace(target:any, value:any) { target.map = override; return value; }

function combine(a,b) { return a+b; }
function weigh(a,b,i) { if (b>4) return a-b*i; return a+b; }
function readLength(a,b,i,list) { return a+i+list.length; }

export function main() {
    const source = [2,,5,];
    source.length = 5;
    const context = {source, seen:"", factor:3};
    const out = source.map(project, context);
    if (context.seen !== "02" || out.length !== 5 || out[0] !== 6 || out[2] !== 15 || 1 in out || 4 in out) return 1;
    const removed = source.filter((v,i) => { source[i] = 77; return v === 5; });
    if (removed.length !== 1 || removed[0] !== 5) return 2;
    const mutable = [1,,3];
    let visited = "";
    mutable.forEach((value,i) => {
        visited += String(value);
        if (i === 0) { mutable[1] = 9; mutable[3] = 4; }
        if (i === 1) mutable.length = 2;
    });
    if (visited !== "19") return 3;
    let calls = 0;
    const first = [1,2,3,4].some(v=>{calls++;return v===2;});
    if (!first || calls !== 2 || ![].every(()=>false) || [].some(()=>true)) return 4;
    if ([1,2,3].every(v=>{calls++;return v<2;}) || calls !== 4) return 5;
    const sparse = [,undefined,,5];
    if (sparse.findIndex((v,i)=>v===undefined) !== 0 || sparse.findLastIndex(v=>v===undefined) !== 2) return 6;
    if (sparse.find(v=>v===5) !== 5 || sparse.findLast((v,i)=>i===1) !== undefined || sparse.findLastIndex(()=>false) !== -1) return 7;
    const seq = [,1,,2,3];
    const fold = (acc,v,i,list) => String(acc) + "/" + String(v) + "@" + String(i) + "=" + String(list.length);
    if (seq.reduce(fold) !== "1/2@3=5/3@4=5" || seq.reduceRight(fold) !== "3/2@3=5/1@1=5") return 8;
    if ([7].reduce(fold, undefined) !== "undefined/7@0=1" || [].reduceRight(fold, 42n) !== 42n) return 9;
    if ([2,3].map(x=>[x,4].reduce((a,b)=>a+b)).filter(v=>v>6)[0] !== 7) return 10;
    const custom = [2];
    const original = custom.map(replace(custom, v=>v+3));
    if (original[0] !== 5 || custom.map(3,4,5) !== 14) return 11;
    const visitor = function(x){return this.mark + x;};
    if ([1].map(visitor, {mark:8})[0] !== 9) return 12;
    const batch = [];
    let sum = 0;
    for (let i=0; i<129; i++) { batch.push(i%9); sum += i%9; }
    if (batch.reduce(combine,0) !== sum || batch.reduceRight(combine,0) !== sum) return 13;
    if ([1,,9,3].reduce(weigh,0) !== -14 || [3,9,,1].reduceRight(weigh,0) !== -5) return 14;
    if ([1,"x",3].reduce(combine,0) !== "1x3" || [1,"x",3].reduceRight(combine,0) !== "3x1") return 15;
    if ([1,2].reduce(readLength,0) !== 5) return 16;
    return 0;
}
