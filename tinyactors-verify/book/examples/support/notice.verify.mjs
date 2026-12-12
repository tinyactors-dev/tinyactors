import { scenario, driver, monitor, oneOf } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

export default scenario({
  target: support(),
  drivers: {
    ann: driver('reporter.scxml', {
      encounter: { repo: 'tinyactors-dev/tinyactors-napi', component: 'examples',
                   title: 'Examples fail on first run', kind: 'tooling', minutes: 20 }
    })
  },
  monitors: { publication: monitor('monitor.scxml', { by: ['id', 'sha'] }) },
  require: { 'notice.fixed': 1, 'done.publication': 1 }
}, async t => {
  const { id } = await t.act('ann', 'encounter')
  const variation = t.draw('variation', oneOf('saved', 'refused', 'hidden', 'silent'))
  if (variation === 'refused')
    t.intercept({ port: 'catalog', event: 'ledger.append', when: d => d.kind === 'fixed' }, 'refuse')
  if (variation === 'hidden' || variation === 'silent') t.omit('commit.fixed')
  if (variation === 'silent') t.intercept({ port: 'probe', event: 'get_issue' }, 'silent')
  await t.world('github.push', {
    repoID: 1001, sha: 'd'.repeat(40), message: 'Build examples\n\nFixes-issue: ' + id
  })
  await t.advance('10m')
  await t.call('ann', 'whoami', {})
  await t.advance('5s')
})
