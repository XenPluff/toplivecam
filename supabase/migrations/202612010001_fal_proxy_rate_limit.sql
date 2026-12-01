-- Separate rate limits for authenticated fal WMA proxy traffic.
-- Lucy's token-issuance quota is intentionally not reused: WMA sends frequent
-- ICE/session heartbeats during an active WebRTC connection.
create table if not exists public.fal_proxy_quotas (
  user_id uuid primary key references auth.users(id) on delete cascade,
  minute_window_started_at timestamptz not null default now(),
  minute_count integer not null default 0 check (minute_count >= 0),
  day_started_on date not null default (now() at time zone 'utc')::date,
  day_count integer not null default 0 check (day_count >= 0),
  updated_at timestamptz not null default now()
);

alter table public.fal_proxy_quotas enable row level security;
revoke all on public.fal_proxy_quotas from anon, authenticated;
grant all on public.fal_proxy_quotas to service_role;

create or replace function public.consume_fal_proxy_quota(p_user_id uuid)
returns table (allowed boolean, minute_remaining integer, day_remaining integer)
language plpgsql
security definer
set search_path = public, pg_temp
as $$
declare
  v_now timestamptz := now();
  v_minute_count integer;
  v_day_count integer;
  v_minute_started timestamptz;
  v_day_started date;
begin
  insert into public.fal_proxy_quotas (user_id)
  values (p_user_id)
  on conflict (user_id) do nothing;

  select minute_count, day_count, minute_window_started_at, day_started_on
    into v_minute_count, v_day_count, v_minute_started, v_day_started
  from public.fal_proxy_quotas
  where user_id = p_user_id
  for update;

  if v_now - v_minute_started >= interval '1 minute' then
    v_minute_count := 0;
    v_minute_started := v_now;
  end if;

  if v_day_started <> (v_now at time zone 'utc')::date then
    v_day_count := 0;
    v_day_started := (v_now at time zone 'utc')::date;
  end if;

  -- A live session sends periodic heartbeats, so this limit is intentionally
  -- higher than the Lucy short-lived-token issuance limit.
  if v_minute_count >= 120 or v_day_count >= 20000 then
    update public.fal_proxy_quotas
      set minute_count = v_minute_count,
          minute_window_started_at = v_minute_started,
          day_count = v_day_count,
          day_started_on = v_day_started,
          updated_at = v_now
    where user_id = p_user_id;
    return query select false, greatest(0, 120 - v_minute_count), greatest(0, 20000 - v_day_count);
    return;
  end if;

  v_minute_count := v_minute_count + 1;
  v_day_count := v_day_count + 1;

  update public.fal_proxy_quotas
    set minute_count = v_minute_count,
        minute_window_started_at = v_minute_started,
        day_count = v_day_count,
        day_started_on = v_day_started,
        updated_at = v_now
  where user_id = p_user_id;

  return query select true, greatest(0, 120 - v_minute_count), greatest(0, 20000 - v_day_count);
end;
$$;

revoke all on function public.consume_fal_proxy_quota(uuid) from public, anon, authenticated;
grant execute on function public.consume_fal_proxy_quota(uuid) to service_role;
