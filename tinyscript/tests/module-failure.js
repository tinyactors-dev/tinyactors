const first = later;
let later = {ok: true};
export function main() {
    try { return first; } catch (e) { return 'an export cannot catch an initialization error'; }
}
