// A generated async body resumes in its defining WASM instance when the job queue runs.
export async function main() {
    const quote = new Function('return async function quote(cents) { const tax = await Promise.resolve(cents); return cents + tax; }')();
    return await quote(21);
}
