import { createAsyncLogic } from "xstate";
import { w as ACT_ACTOR } from "./event-log-DVFZtFQo.mjs";
// src/act.ts
const DEFAULT_ACT_MAX_STEPS = 20;
const ACT_STATE_EXITED = "state exited; stopped";
function isActLogic(logic) {
	return !!logic && typeof logic === "object" && logic.kind === "statelyai.actLogic";
}
function createActActor() {
	const logic = createAsyncLogic({ run: async () => {
		throw new Error(`'${ACT_ACTOR}' has no host execution. Run the machine with createAgentRuntime(...) or provideExecutors(...) and a 'generateText' executor.`);
	} });
	return Object.assign(logic, { kind: "statelyai.actLogic" });
}
export { isActLogic as i, DEFAULT_ACT_MAX_STEPS as n, createActActor as r, ACT_STATE_EXITED as t };
