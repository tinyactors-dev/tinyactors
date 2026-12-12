// One visit. The adapter scopes these calls to a fresh private publication.
export async function postpone(t) {
  await t.call('Charlie', 'subscribe')
  await t.call('Dana', 'subscribe')

  const { now } = await t.call('Alice', 'clock')
  const original = now + 3000
  const release = now + 6000
  await t.act('Alice', 'schedule', { due: original })
  await t.act('Alice', 'postpone', { due: release })

  // Read the subscribers' histories after the old release time.
  await t.call('observer', 'collect', { through: original + 250 })
  await t.call('Dana', 'unsubscribe')
  await t.call('Eli', 'subscribe')
  await t.call('observer', 'collect', { through: release + 1000, final: true })
}
