# TinyActors Verify

[Read the book](book/README.md) · [Run the support lab](book/examples/support/README.md) · [Start with the investigation](book/tutorial/09-investigate.md)

This subproject begins with its user manual. **The book specifies the complete product in the present tense.** The Verify package, adapters and command line described there are design targets. This checkout contains the book, ordinary SCXML charts and an executable Node.js lab. Use the lab to run the examples today. Leave the book's package installation commands for the implementation.

Verify serves application developers asking whether customers can rely on a promise across failures, retries and releases. The [support tests](../tinyactors-support/test/) already simulate GitHub and the passage of time. The book shows how to reuse that work, vary the environment and check each observation as it arrives. Operators get evidence to investigate. The cost falls on the verification process, its stored worlds and any observation feeds an operator enables. The runtime, language bindings and [conformance suite](../tinyactors-test/) are unchanged.

## Check this checkout

From this directory, `mise run test` checks local links, XML well-formedness, JavaScript syntax and the book's embedded examples. The [lab instructions](book/examples/support/README.md) cover the separate integration run using the support server's dependencies. It exercises all six charts on TinyActors with no Verify dependency. Run it again with `--matrix` for the 24 recovery histories.

A change to the book's API belongs in the worked example, the explanation that teaches it and the reference that defines it. Keep observations from running the lab distinct from examples of Verify output. Keep implementation status on this page, outside the reader's path through the book.
