/** Resource identifiers only. Clients resolve them through their bundled asset registry and
 * use a generic fallback for an unknown ID; never interpret these fields as a URL or file path.
 * Visual metadata has no authority over inventory, game effects or entitlement validation.
 */
export interface CatalogPresentation {
  registryVersion: 1;
  iconId: string;
  materialId: string | null;
  rarity: 'common';
  previewId: string | null;
}
const themes = new Set(['neon', 'ocean', 'sunset']);
const items = new Set(['item_haste', 'item_slow', 'item_obscure']);
export function presentationFor(sku: string, kind: string): CatalogPresentation {
  return { registryVersion: 1,
    iconId: kind === 'item' && items.has(sku) ? sku : ['theme', 'skin', 'effect', 'item'].includes(kind) ? kind : 'item',
    materialId: kind === 'theme' && themes.has(sku) ? sku : null,
    rarity: 'common', previewId: null };
}
