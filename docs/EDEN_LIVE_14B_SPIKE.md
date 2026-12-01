# Eden Live 14B integration spike

Status: contract review in progress. This document records the verified provider example and integration constraints. It does not replace or modify the working Lucy 2.6 implementation.

## Target

- fal model: `vast/eden-live-14b-video`
- Transport: fal WMA over WebRTC using `fal.realtime.open(wma(...))`
- Browser capture in the published example: 832 x 480 at 16 FPS, video only
- Received media: video
- Initial client message: `{ type: "configure", prompt, enable_prompt_expansion: true }`
- Resource cleanup: close the realtime session and stop local media tracks.

## Confirmed from the supplied 14B example

The supplied example establishes the model ID, WMA client, proxy URL, receive-video contract, 832x480/16 FPS capture constraints, and configure message. The app should retain the original camera preview while attaching only the returned remote stream to the transformed-output video element.

## Reference image behavior

The supplied 14B example does not show a reference-image field. fal's published Eden Live 5B schema documents an optional `image_url` field for a first-frame visual anchor, but that alone does not prove the 14B contract accepts the same field. A third-party listing describes the 14B model as accepting an optional first-frame reference, but the implementation must verify the 14B-specific AsyncAPI schema before enabling character-library reference images. Do not silently send Lucy's `reference_image_url` field to Eden.

## Session protocol

- Send one `configure` message when the session is opened.
- Handle `configured`, `error`, `pong`, and `stats` server messages explicitly.
- Send prompt changes using the Eden message type only after the model contract is confirmed; do not reuse Lucy's input shape.
- Measure browser output FPS from received video frames. Use provider stats and ping/pong for generation rate and round-trip latency when exposed by the 14B contract.
- On stop, close the peer connection/session and stop the camera tracks only when the user stops the camera, preserving the existing camera-preview workflow.

## Security requirements

The supplied example uses `/api/fal/proxy`. fal explicitly requires this server proxy to be protected by the application's authentication. It must validate the user's Supabase bearer token and apply the app's existing per-user realtime quota before forwarding traffic. Never expose `FAL_KEY` in client code or a `NEXT_PUBLIC_*` variable.

The current Lucy implementation uses a Supabase Edge Function that issues a short-lived Lucy-scoped token. That function is not an Eden proxy and must remain unchanged. The WMA proxy requires a server-side `FAL_KEY` in the Next.js runtime; this is a separate server-only secret configuration from the existing Edge Function secrets.

## Isolation and acceptance

- Keep all Eden work on `eden-live-14b-spike`.
- Keep Lucy 2.6 as the working default and preserve its code path.
- Do not deploy or switch production until the Eden branch passes typecheck, build, authenticated-proxy checks, and a real camera-to-remote-video test.
- Record actual output FPS, startup time, round-trip latency, and provider billing from a live test. The documented input target is 16 FPS, not 30 FPS.

## Branch implementation status

The isolated branch now contains an initial Eden WMA integration path:

- `src/components/live-studio.tsx` adds an engine selector. Lucy remains the default; Eden is selected explicitly for testing.
- Eden opens `wma("vast/eden-live-14b-video")` with `receive: ["video"]` and the live webcam stream.
- The camera track is constrained to 832 × 480 at 16 FPS for the Eden session and restored to the Lucy camera target when the Eden session stops.
- The initial control message is `{ type: "configure", prompt, enable_prompt_expansion: true }`.
- The UI does not report a made-up Eden price. It shows that the provider rate is not yet verified.
- The supplied 14B example does not establish a reference-image field or live prompt-update message. Eden therefore refuses to start while a saved reference image is selected, rather than silently ignoring the selected character. Lucy's reference workflow remains unchanged.
- Eden live prompt editing is intentionally not enabled; stop and restart to apply a changed prompt until the 14B control contract is verified.

### Authenticated fal proxy

- `src/app/api/fal/proxy/route.ts` uses `@fal-ai/server-proxy` and validates each request's Supabase bearer token with `auth.getUser`.
- The proxy allows only the Eden model endpoint and fal's WMA service host.
- The user's Supabase bearer token is used only for application authentication. The proxy explicitly resolves the upstream fal credential from server-only `FAL_KEY`.
- A separate `fal_proxy_quotas` table/RPC applies 120 proxy requests per minute and 20,000 per UTC day per user. This is deliberately separate from Lucy's short-lived token quota because active WMA sessions send periodic heartbeats.
- Apply `supabase/migrations/202612010001_fal_proxy_rate_limit.sql` to the Supabase project before testing the Eden proxy.
- Local/server environment must provide `FAL_KEY` and `SUPABASE_SERVICE_ROLE_KEY` as server-only secrets, alongside the existing public Supabase URL and publishable key. Never prefix either secret with `NEXT_PUBLIC_`.

### Not yet verified

No typecheck, production build, browser/WebRTC test, or provider billing test has been run from this remote branch. No Supabase migration has been applied, no deployment has been made, and Lucy remains the default engine. Eden must pass the real webcam-to-remote-video acceptance test before any production switch.
