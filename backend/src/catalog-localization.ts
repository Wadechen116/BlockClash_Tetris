export const TRANSLATION_LOCALES = Object.freeze(['zh-CN', 'en', 'th', 'vi', 'ja', 'ko', 'ru'] as const);
export type TranslationLocale = typeof TRANSLATION_LOCALES[number];
export interface CatalogTranslation { name: string; description: string }
export type CatalogTranslations = Partial<Record<TranslationLocale, CatalogTranslation>>;
export type CatalogTranslationPatch = Partial<Record<TranslationLocale, CatalogTranslation | null>>;
export type LocalizedCatalog = { 'zh-TW': CatalogTranslation } & CatalogTranslations;

/** Correlated scalar expression: include in the SAME catalog SELECT for a consistent snapshot. */
export const CATALOG_LOCALIZED_SQL = `COALESCE((SELECT jsonb_object_agg(l.locale,
  jsonb_build_object('name',l.name,'description',l.description))
  FROM catalog_localizations l WHERE l.sku=catalog.sku),'{}'::jsonb) AS localized`;

/** zh-TW is always sourced from the authoritative base fields; missing translations stay absent. */
export function localizedCatalog(name: string, description: string, translations: unknown = {}): LocalizedCatalog {
  const result: LocalizedCatalog = { 'zh-TW': { name, description } };
  if (translations && typeof translations === 'object' && !Array.isArray(translations)) {
    const source = translations as Record<string, unknown>;
    for (const locale of TRANSLATION_LOCALES) {
      const value = source[locale];
      if (!value || typeof value !== 'object' || Array.isArray(value)) continue;
      const row = value as Record<string, unknown>;
      if (typeof row.name === 'string' && typeof row.description === 'string') {
        result[locale] = { name: row.name, description: row.description };
      }
    }
  }
  return result;
}
