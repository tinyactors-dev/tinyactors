// Orders rejected by errors the runtime throws (a missing customer, a malformed reference), caught
// in the module tens of thousands of times in one call: each throw leaves the runtime's C frames
// for the module's catch, which must not cost the runtime's stack anything.
export function main() {
    let missing = 0, malformed = 0;
    for (let i = 0; i < 20000; i++) {
        const order = i % 2 ? null : { customer: null };
        try {
            order.customer.id;
        } catch (error) {
            if (error instanceof TypeError) missing++;
        }
        try {
            decodeURIComponent(`ref-${i}%${String.fromCharCode(48 + (i % 40))}`);
        } catch (error) {
            if (error instanceof URIError) malformed++;
        }
    }
    return { missing, malformed };
}
