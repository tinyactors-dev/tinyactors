// A retained shipment's attachments exceed the small-heap collection allowance. Repeated
// transient uploads must neither lose those attachments nor leave a permanently large target.
let shipment = [];
let archive = null;

export function main() {
    shipment = [];
    for (let i = 0; i < 24; i++) {
        const attachment = new Uint8Array(1024 * 1024);
        attachment[0] = i;
        attachment[attachment.length - 1] = 100 + i;
        shipment.push(attachment);
    }
    let uploaded = 0;
    for (let i = 0; i < 48; i++) {
        const upload = new Uint8Array(1024 * 1024);
        upload[0] = i;
        uploaded += upload[0] + upload.length;
    }
    let checked = 0;
    for (let i = 0; i < shipment.length; i++) {
        const attachment = shipment[i];
        checked += attachment[0] + attachment[attachment.length - 1];
    }
    shipment = [];
    return [uploaded, checked];
}

// The Node host checks this separately: the interpreter's default heap ceiling is smaller.
// Doubling a 160 MiB live size puts the next target beyond the fixed 256 MiB heap. Leave scratch
// and collect before the transient uploads spend the gap, also on subsequent export calls.
export function capacity() {
    if (archive === null) {
        archive = new Uint8Array(160 * 1024 * 1024);
        archive[0] = 17;
        archive[archive.length - 1] = 23;
    }
    let uploaded = 0;
    for (let i = 0; i < 32; i++) {
        const upload = new Uint8Array(4 * 1024 * 1024);
        upload[0] = i;
        uploaded += upload[0];
    }
    return uploaded + archive[0] + archive[archive.length - 1];
}
