import type { CatalogPresentation } from './presentation';
import type { LocalizedCatalog } from './catalog-localization';

export interface Profile {
  id: string;
  name: string;
  coins: number;
  gems: number;
  mmr: number;
  inventory: { sku: string; qty: number }[];
  equipped: { theme: string; skin: string };
}

export interface CatalogItem {
  sku: string;
  name: string;
  kind: 'theme' | 'skin' | 'effect' | 'item';
  price: number;
  currency: 'coins' | 'gems';
  stackable: boolean;
  description: string;
  presentation: CatalogPresentation;
  localized: LocalizedCatalog;
}

export interface PurchaseInput { sku: string; qty: number; purchaseId: string }
export interface ItemUseContext { matchId: string; targetId: string; rulesVersion: string }
export interface MatchResult { playerId: string; won: boolean }
