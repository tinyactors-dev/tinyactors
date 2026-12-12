# Follow a reader who changes address

[Book](../README.md) / Guide

Dana subscribes with a work address, changes jobs, and replaces it with a personal address. An old employer might now control the previous inbox.

A test that keys everything by address may treat these as two readers. A test keyed only by account may miss where private content went.

## Write the address policy first

For this exercise, suspend pending work when an address is removed. Require verification of the new address. Never silently redirect a message the provider already accepted. If the old outcome is unknown, ask for review before creating another send.

| When Dana changes address | What the monitor should examine |
|---|---|
| Before dispatch | Any later attempt targeting the retired address |
| After acceptance | Whether the system tried to send a second copy |
| During a timeout | Whether reconciliation established the original outcome |
| After unsubscribing and joining again | Whether a new subscription revived old campaigns |

## Keep identity and destination separate

Retain a stable account ID, a subscription period and a destination version on observed events. The logical delivery key identifies the promise. The destination version tells you which address was authorized when the request left.

Generate both orders of the address update and the gateway acceptance. Keep the request time as well. A late arrival at the former address may be beyond Superstack’s control, while a fresh submission after removal is directly actionable.

The lab assumes one address per subscriber. This exercise adds a new consent rule. See [the audience chapter](../tutorial/08-notice.md) for the simpler starting point.

[Back to the book](../README.md)
