/** One server-owned virtual-currency policy. This is not a payment or cash-value contract. */
export const CURRENCY_POLICY = Object.freeze({
  currency: 'coins' as const,
  displayName: '遊戲幣',
  initialGrant: 500,
  matchRewards: Object.freeze({ win: 25, other: 10 }),
  realMoneyEnabled: false,
  offlineRewards: false,
});

export interface WalletPolicy {
  currency: 'coins';
  displayName: string;
  initialGrant: number;
  matchRewards: { win: number; other: number };
  realMoneyEnabled: boolean;
  offlineRewards: boolean;
}

/** Return a detached response object; callers cannot mutate the server's active policy. */
export function walletPolicy(): WalletPolicy {
  return { ...CURRENCY_POLICY, matchRewards: { ...CURRENCY_POLICY.matchRewards } };
}
