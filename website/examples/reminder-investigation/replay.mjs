import { createWorld, rerun } from './simulation.mjs';

export async function replayReminders(compiled, useMailboxPolicy) {
  const world = await createWorld(compiled, { useMailboxPolicy });
  try {
    await world.advance(3);
    await world.navigate(rerun);
    await world.advance(2);
    world.closeBrowser();
    await world.openBrowser();
    await world.advance(2);
    return world.snapshot();
  } finally {
    world.close();
  }
}
