import './queue.js';
import {} from './consumer.js';
import './consumer.js';
import {length} from './queue.js';
let n = 0;
n += length();
const saved = n;
n = (() => saved + 1)();
console.log(Number(n));
