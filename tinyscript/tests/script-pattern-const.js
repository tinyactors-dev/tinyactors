// A classic script: an assignment pattern that writes the script's const throws a TypeError after
// its value is computed; one that writes a const in its dead zone throws a ReferenceError.
const shippingRate = 5;
let computed = 0;
try { [shippingRate] = [(computed++, 7)]; throw 1; } catch (error) { if (!(error instanceof TypeError)) throw error; }
try { ({ handlingFee } = { handlingFee: 2 }); throw 2; } catch (error) { if (!(error instanceof ReferenceError)) throw error; }
const handlingFee = 1;
if (shippingRate !== 5 || computed !== 1 || handlingFee !== 1) throw 3;
console.log("ok");
