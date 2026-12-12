# 1. One timeout, two inboxes

[Book](../README.md) / Tutorial

At 09:00 Alice publishes *Spring tides* in her newsletter, *Field Notes*. Charlie subscribes. He expects one email.

At 09:02 the worker sending Charlie’s copy asks an email service to deliver it. We’ll call that service the **gateway**. The worker waits for a reply. None arrives.

Imagine you’re on call. You have a button marked **Send again**. Would you press it?

## Try both answers

Open [the three-reader lab](https://ta-verify.exe.xyz/lab?size=3). You can also follow along with the table below. The lab runs two versions of the morning side by side.

In **A**, the gateway accepted the request. A message reached Charlie. Only the reply to the worker was lost.

In **B**, the request itself went missing. The gateway never heard from the worker.

| What the worker does after recovery | A · Reply lost | B · Request lost |
|---|---|---|
| Send again | Charlie gets two emails | Charlie gets one |
| Stop on timeout | Charlie gets one | Charlie gets none |

Try switching **On recovery** between these choices. Everything the worker could see before deciding was identical. You can see both inboxes because you're running the experiment.

This is the first useful habit of verification. Pick a person who would notice a mistake. Decide what evidence they would have.

## Turn a promise into a test

For now assume Charlie stays subscribed and the mail service recovers in time.

> By 09:20 Charlie should have one copy of *Spring tides*. A second copy is a failure whenever it arrives.

A rule we expect to hold across many possible histories is called a **property**. Property testing varies the history and checks the rule each time. A history that breaks the rule is a **counterexample**. You’ve just found one for each button.

What if the worker could ask the gateway to recognize a request it has seen before? Try **Reuse the delivery key**. We’ll examine exactly what the gateway has to remember in chapter 11.

## Where statecharts come in

You may have used XState or TinyActors to make a button wait for a reply. We can give a chart two other jobs. One chart plays Alice. Another watches on Charlie’s behalf, remembering that a copy is due even while Superstack restarts.

The [lab](../examples/superstack/README.md) is a small simulation. All the inboxes belong to the experiment. We'll start with the simplest chart in the story, the one that presses Publish.

---

[Next · Let Alice publish a post](02-people.md)
