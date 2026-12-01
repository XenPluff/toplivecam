import { createClient } from "@supabase/supabase-js";
import { createRouteHandler } from "@fal-ai/server-proxy/nextjs";

export const runtime = "nodejs";
export const dynamic = "force-dynamic";

const EDEN_MODEL = "vast/eden-live-14b-video";
const supabaseUrl = process.env.NEXT_PUBLIC_SUPABASE_URL;
const supabasePublishableKey = process.env.NEXT_PUBLIC_SUPABASE_PUBLISHABLE_KEY;
const serviceRoleKey = process.env.SUPABASE_SERVICE_ROLE_KEY;

const authClient =
  supabaseUrl && supabasePublishableKey
    ? createClient(supabaseUrl, supabasePublishableKey, {
        auth: { persistSession: false, autoRefreshToken: false },
      })
    : null;

const adminClient =
  supabaseUrl && serviceRoleKey
    ? createClient(supabaseUrl, serviceRoleKey, {
        auth: { persistSession: false, autoRefreshToken: false },
      })
    : null;

const proxy = createRouteHandler({
  // WMA bridge app-scoped requests are also checked against this endpoint list.
  allowedEndpoints: [EDEN_MODEL],
  allowUnauthorizedRequests: false,
  isAuthenticated: async (behavior) => {
    const rawAuthorization = behavior.getHeader("authorization");
    const authorization = Array.isArray(rawAuthorization)
      ? rawAuthorization[0]
      : rawAuthorization;

    if (
      typeof authorization !== "string" ||
      !authorization.startsWith("Bearer ") ||
      !authClient ||
      !adminClient
    ) {
      return false;
    }

    const accessToken = authorization.slice("Bearer ".length);
    const { data, error } = await authClient.auth.getUser(accessToken);
    if (error || !data.user) return false;

    const { data: quotaRows, error: quotaError } = await adminClient.rpc(
      "consume_fal_proxy_quota",
      { p_user_id: data.user.id },
    );

    return !quotaError && quotaRows?.[0]?.allowed === true;
  },
  // Do not let the user's Supabase bearer token become the fal API credential.
  // The provider key is resolved only on the server.
  resolveFalAuth: async () => {
    const falKey = process.env.FAL_KEY;
    return falKey ? `Key ${falKey}` : undefined;
  },
});

export const GET = proxy.GET;
export const POST = proxy.POST;
export const PUT = proxy.PUT;
