// A module's top-level class is a module binding: its declaration initializes it before main runs.
class Basket {
    items = 2;
    count() { return this.items + 1; }
}
export function main() { return new Basket().count() === 3 ? 0 : 1; }
