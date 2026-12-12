# Listen to a service without sending it requests

[Book](../README.md) / Guides

You can run a monitor on a recording of real events. For your first recording, choose a question you can answer from one conversation. “When I ask for issue 2 and the request succeeds, do I get issue 2?”

All we need is a request number to match the two messages, and the issue number on each. We can leave the private text of the issue out of the recording.

## Save the question, then compare the answer

Save this as `identity.scxml`. The first transition remembers the requested ID in `expected`. The second compares it with the answer. Look for the message that says a comparison took place, even on a good day when every ID agrees.

```xml
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
       datamodel="ecmascript" initial="waiting">
  <datamodel><data id="request"/><data id="expected"/></datamodel>
  <state id="waiting">
    <transition event="call.get_issue" target="reading">
      <assign location="expected" expr="_event.data.id"/>
    </transition>
  </state>
  <state id="reading">
    <transition event="reply.issue" target="done">
      <if cond="_event.data.id !== expected">
        <send type="urn:findings" event="wrongDetail" namelist="request expected"/>
      </if>
      <send type="urn:findings" event="checked"/>
    </transition>
  </state>
  <final id="done"/>
</scxml>
```

Create `identity.verify.mjs`. Give each request its own copy of the chart. The one-minute limit prevents unanswered requests from accumulating forever. For this first exercise, a request that never receives a successful detail answer ends up inconclusive.

```js
import { scenario, monitor } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

export default scenario({
  target: support(),
  monitors: { identity: monitor('identity.scxml', {
    by: ['request'], start: 'call.get_issue', ttl: '1m'
  }) },
  require: { checked: 1 }
}, async () => {})
```

## Check a two-line recording

Copy [the sample feed](../reference/cli.md#observation-feeds) into `/tmp/detail.jsonl`. Each line describes one observation. Run it once, then change only the issue ID on the second line.

```sh
ta-verify observe identity.verify.mjs --feed file:///tmp/detail.jsonl
```

The original pair agrees. The edited pair should produce `wrongDetail`. If you change the request number instead, the monitor can't match the answer to its question. That's a different problem.

## Before connecting a continuing feed

Keep credentials, attachment contents and signed links out of the feed. If you replace real IDs with invented ones, give the same ID the same replacement wherever it appears.

Count completed checks alongside errors. When an event goes missing, mark the affected time interval incomplete. A quiet monitor might simply have lost its connection.

In this mode Verify sends no requests to the service. If a question needs an investigator, take a suitably anonymized copy into a private test installation. Even a read with someone's login can change which messages they'll see later.

[Back to the book](../README.md)
