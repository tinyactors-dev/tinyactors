// The designed Verify interface. The book's Node runner executes this same episode.
import { scenario, driver, monitor } from '@tinyactors/verify'
import { superstackHTTP } from '@tinyactors/verify/examples/superstack'
import { postpone } from './postpone.mjs'

export default scenario({
  target: superstackHTTP({ config: process.env.SUPERSTACK_CONFIG }),
  drivers: { Alice: driver('postponing.scxml') },
  monitors: { embargo: monitor('embargo.scxml', { by: ['post', 'reader'], start: 'scheduled' }) },
  require: { confirmed: 1, 'done.embargo': 3 }
}, postpone)
