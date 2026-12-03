export function main(args: string[]): void {
  if (/^(?:ORD-[0-9][0-9][0-9]+|INV-[0-9][0-9][0-9]+)$/.test(args[0])) {
    console.log("valid");
  } else {
    console.log("invalid");
  }
}
