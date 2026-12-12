import assert from 'node:assert/strict'
import { scenario, driver, monitor, oneOf } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

export default scenario({
  target: support(),
  drivers: {
    ann: driver('reporter.scxml', {
      encounter: { repo: 'tinyactors-dev/tinyactors-napi', component: 'examples',
                   title: 'Examples fail on first run', kind: 'tooling', minutes: 20 }
    }),
    bob: driver('maintainer.scxml', {
      accept: {}, rename: { title: 'Build missing native addon before running examples' }
    }),
    cy: driver('reporter.scxml', { describe: { minutes: 50 }, link: { minutes: 50 } })
  },
  monitors: { repeat: monitor('repeat.scxml') },
  require: { repeatChecked: 1 }
}, async t => {
  const { id } = await t.act('ann', 'encounter')
  await t.act('bob', 'review', { id })
  await t.act('bob')
  const title = t.lastInput('bob').data.title ?? t.lastInput('ann').data.title
  const text = 'Run mise run build first'
  await t.act('bob', 'share', { text })
  const mode = t.draw('recovery', oneOf('live', 'restart', 'rebuild'))
  if (mode !== 'live') await t.restart(mode)
  const model = t.draw('classifier', oneOf('pass', 'unavailable'))
  t.intercept({ port: 'decide', event: 'decide' }, model)
  const read = await t.act('cy', 'open', { id })
  assert.equal(read.id, id)
  assert.equal(read.title, title)
  assert.equal(read.workaround?.text, text)
  await t.act('cy')
})
