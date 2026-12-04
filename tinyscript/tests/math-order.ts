function change(values:unknown, next:number) { values[0] = next; return 5; }
export function main() {
    const values=[1];
    if (Math.max(values,change(values,9)) !== 9) return 1;
    if (Math.min(3,values,change(values,-2),7) !== -2) return 2;
    if (Math.abs(values,change(values,-8),Symbol()) !== 8) return 3;
    if (Math.max(values,Math.min(values,change(values,11))) !== 11) return 4;
    if (!Number.isNaN(Math.max({},0))) return 5;
    return 0;
}
