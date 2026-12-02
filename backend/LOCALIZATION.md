# Catalog localization for native clients

Migration 005 adds `catalog_localizations`, with a `(sku, locale)` primary key and catalog foreign key. Supported translation locales are `zh-CN`, `en`, `th`, `vi`, `ja`, `ko`, `ru`. `zh-TW` remains the existing catalog `name` and `description`; it is never duplicated in the translation table. Expected database schema is now 5.

Public `GET /v1/catalog` and native administration `GET /admin/v1/catalog` both include:

```json
{
  "localized": {
    "zh-TW": { "name": "基本名稱", "description": "基本說明" },
    "en": { "name": "Name", "description": "Description" }
  }
}
```

Existing `items`, base `name`/`description`, rules, presentation metadata and wallet policy remain present. Missing optional translations are absent, not populated with fabricated text. Native clients choose their fallback presentation. Returned text must be rendered as plain text, not HTML.

## Native administration writes

Catalog create accepts optional `localized` containing any subset of the seven translation locales. Every supplied value must be a complete `{name, description}` object. Name is nonempty, NFC-normalized, trimmed and limited to 96 Unicode code points. Description is NFC-normalized, may be empty and is limited to 4096 code points. Existing control/format character restrictions also apply. Unknown locale names or object fields, a description without its name, and attempts to write `zh-TW` through this map return 400.

Catalog PATCH accepts the same optional partial map and still requires `expectedVersion`. Non-null entries replace that locale's complete name/description pair. `null` deletes that locale only; omitted locales remain unchanged. Null is not accepted on create. A request whose only change is an empty localization map is rejected as a no-op. Edit base `name`/`description` to maintain `zh-TW`.

Example:

```json
{
  "expectedVersion": 3,
  "localized": {
    "en": { "name": "Updated name", "description": "" },
    "ja": null
  }
}
```

Base version, localization upserts/deletes and before/after audit records commit in one transaction. Locale-only edits also increment version. The writer first locks the base catalog row, checks its version and then reads translations using a new statement snapshot. This prevents an old scalar-subquery snapshot after waiting for another writer. Public/admin catalog reads aggregate base and translated text in one SQL statement. A stale version produces 409 with no partial locale changes.

## Initial draft translations

Migration 005 contains 42 initial draft entries (six existing built-in SKUs × seven locales), copied from `docs/i18n/catalog_localized_draft.json`, NFC-normalized and SQL-escaped. It inserts only for existing SKUs and uses `ON CONFLICT DO NOTHING`; it never overwrites base fields or existing translations. The parent reviewed effect direction and the zh-TW/zh-CN/English wording. Thai, Vietnamese, Japanese, Korean and Russian copy still require native-speaker review before claiming final commercial localization. Effect numbers remain in the versioned rules, not marketing translation strings.

## Validation scope

`catalog-localization.test.ts` tests strict validation, partial preservation, deletion, version checks, rollback and public/admin consistency using real services plus a sequential SQL-protocol fake. It does not prove PostgreSQL semantics. The opt-in `catalog-localization-postgres.integration.test.ts` uses an isolated schema when `TEST_DATABASE_URL` is provided, applying real migrations and testing concurrent version conflicts and rollback. A skipped integration suite is not database verification. No database, Docker or platform build is required by the pure tests.
