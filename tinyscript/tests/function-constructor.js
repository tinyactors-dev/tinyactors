// new Function and Function(): CreateDynamicFunction compiled at run time, the same output as Node in strict mode.
const add = new Function("a", "b", "return a + b");
console.log(add(2, 3), add.name, add.length, String(add));
const f = Function("return 7");
console.log(f(), f.toString(), Object.getPrototypeOf(f) === Function.prototype);
try { new Function("a", "return a +"); } catch (e) { console.log(e.name); }
try { new Function("/*", "*/){"); } catch (e) { console.log("inject", e.name); }
try { new Function("a)", "{"); } catch (e) { console.log("inject2", e.name); }
const C = new Function("this.x = 1");
console.log(new C().x, typeof C.prototype, C.prototype.constructor === C, Function() + "");
console.log(new Function("a,b", "c", "return a+b+c")(1, 2, 3), new Function("x", 2) + "");
console.log(new Function("...rest", "return rest.length")(1, 2, 3), new Function("a = 4", "{b}", "return a + b")(undefined, {b: 1}));
console.log(Function.call(null, "return 3")(), Function.apply(null, ["x", "return x"])(9), Reflect.construct(Function, ["return 1"])());
const bound = Function.bind(null, "q");
console.log(bound("return q * 2")(4));
try { Function("return x")(); } catch (e) { console.log(e.name); }
console.log([1, 2, 3].map(new Function("v", "return v * 10")).join());
