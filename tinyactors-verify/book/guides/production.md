# Observe a service without driving it

[Book](../README.md) / Guides

Begin with a shadow feed in a private environment. You need a stream of facts and a statement of what that stream can miss. You do not need an account that can file reports.

## Use a passive contract

Choose a promise visible at one boundary. For example, an issue detail requested by ID must return that ID when it succeeds. Record `call.get_issue` and `reply.issue` with a unique request key and an issue ID on both sides. Keep a new monitor per request.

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

Save as `identity.scxml`. Use the support imports from [chapter 1](../tutorial/01-first.md) for `identity.verify.mjs`.

```js
export default scenario({
  target: support(),
  monitors: { identity: monitor('identity.scxml', {
    by: ['request'], start: 'call.get_issue', ttl: '1m'
  }) },
  require: { checked: 1 }
}, async () => {})
```

Feed successful pairs, then a deliberately mismatched pair, using the [feed format](../reference/cli.md). In this exercise unsuccessful requests expire as inconclusive. In a complete feed, handle refusals and errors explicitly.

```sh
ta-verify observe identity.verify.mjs --feed file:///tmp/detail.jsonl
```

## Move to continuing observation

Use stable pseudonyms across related messages. Exclude credentials, attachment content, signed links and unrelated fields at collection time. Record transport drops and lag. A late reply after a gap cannot prove a timeout. Terminate the affected observation interval as incomplete and reestablish a known starting point.

Track completed comparisons per minute alongside violations. Alert on missing traffic separately. In observe mode, driver sends are disabled. If the publication monitor invokes its investigator, the unanswered probe leaves insufficient evidence. Export a sanitized incident and investigate inside an isolated copy. Even a read with a real person's login can change their next visit.

[Back to the book](../README.md)
