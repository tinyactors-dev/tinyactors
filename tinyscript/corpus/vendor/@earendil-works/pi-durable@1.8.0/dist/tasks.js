import { checkIdentity } from "./ids.js";
/** Define an executable task. Register it in the registry so a Harness can run tasks of its kind. */
export function defineTask(definition) {
    checkIdentity("Task kind", definition.name);
    return { definition };
}
//# sourceMappingURL=tasks.js.map