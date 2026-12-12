import { scenario, driver, monitor, oneOf } from '@tinyactors/verify'
import { superstack } from '@tinyactors/verify/examples/superstack'

export default scenario({
  target: superstack({ audience: ['charlie'], policy: 'retry' }),
  drivers: { alice: driver('author.scxml') },
  monitors: { inbox: monitor('expectation.scxml', { by: ['key'] }) },
  require: { expected: 1, 'send.timeout': 1, deadline: 1 }
}, async t => {
  t.intercept({ port: 'gateway', event: 'submit' },
    t.draw('loss', oneOf('silent', 'loseReply')))
  await t.act('alice', 'publish', { publication: 'field-notes', title: 'Spring tides' })
  await t.advance('10m')
  await t.restart('restart')
  await t.advance('10m')
})
