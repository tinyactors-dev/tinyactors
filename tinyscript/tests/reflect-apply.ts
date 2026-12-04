function collect(a,b,c) {
    return String(this) + "/" + String(a) + "/" + String(b) + "/" + String(c);
}

export function main() {
    if (Reflect.apply(collect,"socket",[,2,3]) !== "socket/undefined/2/3") return 1;
    const inherited = {length:"2.9", "0":7, "1":9};
    const args = Object.create(inherited);
    args[1] = "own";
    if (Reflect.apply(collect,null,args) !== "null/7/own/undefined") return 2;
    args.length = -1;
    if (Reflect.apply(collect,undefined,args) !== "undefined/undefined/undefined/undefined") return 3;
    if (!Reflect.apply(Object.prototype.hasOwnProperty,args,["length"])) return 4;
    const ctx = { value:7, make:function(){return x => this.value+x;} };
    if (Reflect.apply(ctx.make(),{value:100},[2]) !== 9) return 5;
    let order = "";
    const note = (letter,value) => { order += letter; return value; };
    const result = Reflect.apply(note("T",collect),note("R",42),note("A",[3]),note("X",1));
    if (order !== "TRAX" || result !== "42/3/undefined/undefined") return 6;
    if (Reflect.apply(collect,null,new Set()) !== "null/undefined/undefined/undefined") return 7;
    return 0;
}
