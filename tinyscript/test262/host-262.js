// The $262 object test262's INTERPRETING.md asks a host to define, as much of it as
// Tinyscript's runner provides: run-one.sh appends this file after print and before the
// harness. Its members are added here as the runner gains them.
var $262 = (function () {
  var transfer = ArrayBuffer.prototype.transfer;
  return {
    // DetachArrayBuffer (ECMA-262 25.1.3.5): transfer detaches its receiver.
    detachArrayBuffer: function (buffer) {
      transfer.call(buffer);
      return null;
    },
  };
})();
