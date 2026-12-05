// A worker process as the server sees it (slice 10 §3): forked with V8 serialization as a
// detached process group (the whole tree can be killed), stdout and stderr piped (the stderr tail kept, both mirrored to
// the server's own when the app takes no output), its IPC link made at the fork so the child's `hello` and early holds
// are queued, never lost; control messages, the link's close and the exit are told as they happen. Its link is closed
// at its exit, before the exit is told (decision "A worker's exit is published after its link's work ended").
import { fork } from "node:child_process";
import { ipcLink, TellingLink } from "../../link/index.js";
import { controlOf, envelope } from "./control.js";
/** How much of a worker's stderr is kept for its failure: 4 KiB. */
const STDERR_TAIL = 4096;
/** A control message to a child that is gone: dropped (its exit or link close tells). */
const ignoreSendError = () => { };
/** One forked worker process. */
export class WorkerProcess {
    pid;
    startedAt = Date.now();
    /** The link to the child's host, made at the fork. */
    link;
    /** Resolves with its exit; every process it spawned is killed then, and its link closed. */
    exited;
    #child;
    #stderr = "";
    constructor(options, events) {
        const child = fork(options.entry, [], {
            env: { ...process.env, ...options.env },
            execArgv: [...(options.execArgv ?? [])],
            detached: true,
            serialization: "advanced",
            stdio: ["ignore", "pipe", "pipe", "ipc"],
        });
        this.#child = child;
        this.pid = child.pid ?? -1;
        for (const stream of ["stdout", "stderr"]) {
            child[stream]?.on("data", (chunk) => {
                if (stream === "stderr")
                    this.#stderr = (this.#stderr + chunk.toString("utf8")).slice(-STDERR_TAIL);
                if (options.onOutput !== undefined)
                    options.onOutput(stream, chunk);
                else
                    process[stream].write(chunk);
            });
        }
        const link = new TellingLink(ipcLink(child), events);
        this.link = link;
        child.on("message", (message) => {
            const control = controlOf(message);
            if (control !== undefined)
                events.control(control);
        });
        this.exited = new Promise((resolve) => {
            const ended = (exit) => {
                // However the leader ended, nothing it spawned outlives it.
                this.#killGroup();
                // Before anyone hears of the exit: what it sent and the channel still holds is never handled, and the
                // calls it made are aborted (the channel closes by itself only later, on its own event).
                link.end();
                resolve(exit);
                events.exited(exit);
            };
            child.once("exit", (code, signal) => ended({ code, signal }));
            // A fork that failed (no `exit` follows).
            child.once("error", () => {
                if (child.pid === undefined)
                    ended({ code: null, signal: null });
            });
        });
    }
    /** The last bytes it wrote to stderr, if any. */
    get stderrTail() {
        return this.#stderr === "" ? undefined : this.#stderr;
    }
    /** Sends a control message; dropped when the child is gone (its exit tells). */
    send(message) {
        if (this.#child.connected)
            this.#child.send(envelope(message), ignoreSendError);
    }
    /** Kills the child and every process it spawned. */
    kill() {
        if (!this.#killGroup())
            this.#child.kill("SIGKILL");
    }
    /** Kills the process group; `false` when there is none. */
    #killGroup() {
        try {
            process.kill(-this.pid, "SIGKILL");
            return true;
        }
        catch {
            return false;
        }
    }
}
//# sourceMappingURL=process.js.map