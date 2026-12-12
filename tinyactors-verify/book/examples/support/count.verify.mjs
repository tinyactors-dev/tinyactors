import { scenario, driver, monitor, oneOf } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

const problem = {
  repo: 'tinyactors-dev/tinyactors-napi', component: 'examples',
  title: 'Examples fail on first run', kind: 'tooling', minutes: 20
}

export default scenario({
  target: support(),
  drivers: {
    ann: driver('reporter.scxml', { encounter: problem }),
    cy: driver('reporter.scxml', { describe: { minutes: 50 }, retry: {} })
  },
  monitors: { receipts: monitor('receipts.scxml') },
  require: { checked: 3 }
}, async t => {
  const { id } = await t.act('ann', 'encounter')
  await t.act('cy', 'open', { id })
  t.intercept({ port: 'catalog', event: 'ledger.append', when: d => d.kind === 'counted' },
              oneOf('pass', 'refuse'))
  const answer = await t.act('cy', 'describe')
  if (answer.answer === 'failed') await t.act('cy', 'retry')
})
