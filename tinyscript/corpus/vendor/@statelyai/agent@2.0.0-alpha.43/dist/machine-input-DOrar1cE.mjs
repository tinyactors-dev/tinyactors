import { G as getRegisteredAgentExecutionOptions, ft as AgentError, nt as isStandardSchema, st as validateSchemaSync } from "./event-log-DVFZtFQo.mjs";
// src/internal/machine-input.ts
function resolveMachineInput(machine, input, caller) {
	if (input === void 0) return input;
	const schema = getRegisteredAgentExecutionOptions(machine).schemas?.input;
	if (!isStandardSchema(schema)) return input;
	try {
		return validateSchemaSync(schema, input);
	} catch (error) {
		throw new AgentError("invalid-machine-input", `${caller}: machine input failed validation against the declared input schema: ${error instanceof Error ? error.message : String(error)}`, { cause: error });
	}
}
export { resolveMachineInput as t };
