function shifted(x,n){return x>>n;}
function earlier(){return 2;}
function later(){return 3;}
export function main(){
    if ((earlier()<<later()) !== 16 || (earlier()^later()) !== 1) return 1;
    if ((~1 + 3 << 2) !== 4 || (8 | 7 ^ 1 & 3) !== 14) return 2;
    if ((-1 >>> 0) !== 4294967295) return 3;
    if ((0x100000001 | 0) !== 1 || (1e300 & 1) !== 0 || (~NaN) !== -1) return 4;
    if (shifted(-18446744073709551615n,32n) !== -4294967296n) return 5;
    if ((~4294967295n) !== -4294967296n || (~0n) !== -1n) return 6;
    if ((-3n << -1n) !== -2n || (1n >> -65n) !== 36893488147419103232n) return 7;
    if ((-3n >> 1234567890123456789012345n) !== -1n || (0n << 1234567890123456789012345n) !== 0n) return 8;
    var x='5';
    const get=()=>x;
    x &= 3;
    if(get() !== 1) return 9;
    let a=-1;
    a >>>= 1;
    a ^= 1;
    a <<= 1;
    if(a !== -4) return 10;
    let b=-33n;
    b >>= 2n;
    b |= 16n;
    if(b !== -9n) return 11;
    if ((true | false) !== 1 || ('17' & 3) !== 1 || (null<<4) !== 0) return 12;
    if ((8 < 1 << 4) !== true || (8 > 16 >> 2) !== true || (2 <= 9 >>> 2) !== true) return 13;
    if ((3 < 1 + 1 << 1) !== true || (1 in [0,1] === true) !== true) return 14;
    if ((4n >= 2n << 2n) !== false || (4 >= 3 & 1) !== 1) return 15;
    return 0;
}
