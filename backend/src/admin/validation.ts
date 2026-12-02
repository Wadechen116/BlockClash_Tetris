import { ApiError } from '../errors';
import { fields, identifier, object, uuid } from '../validation';
import { TRANSLATION_LOCALES } from '../catalog-localization';
import type { CatalogTranslations, CatalogTranslationPatch } from '../catalog-localization';

export interface CatalogCreate {
  sku: string;
  name: string;
  kind: 'theme' | 'skin' | 'effect' | 'item';
  price: number;
  currency: 'coins' | 'gems';
  stackable: boolean;
  description: string;
  active: boolean;
  localized?: CatalogTranslations;
}
export interface CatalogPatch {
  expectedVersion: number;
  name?: string;
  price?: number;
  description?: string;
  active?: boolean;
  localized?: CatalogTranslationPatch;
}
export interface Page { limit: number; offset: number }

function invalid(message: string): never { throw new ApiError('invalid_request', message); }
function text(value: unknown, label: string, max: number, empty = false): string {
  if (typeof value !== 'string') return invalid(`Invalid ${label}.`);
  const normalized = value.normalize('NFC').trim();
  if ((!empty && !normalized) || [...normalized].length > max || /[\p{Cc}\p{Cf}\p{Cs}]/u.test(normalized)) {
    return invalid(`Invalid ${label}.`);
  }
  return normalized;
}
function description(value: unknown): string {
  if (typeof value !== 'string') return invalid('Invalid description.');
  const normalized = value.normalize('NFC');
  if ([...normalized].length > 4096 || /[\p{Cf}\p{Cs}\x00-\x08\x0b\x0c\x0e-\x1f\x7f]/u.test(normalized)) {
    return invalid('Invalid description.');
  }
  return normalized;
}
function integer(value: unknown, label: string, min: number, max: number): number {
  if (typeof value !== 'number' || !Number.isSafeInteger(value) || value < min || value > max) return invalid(`Invalid ${label}.`);
  return value;
}
function boolean(value: unknown, label: string): boolean {
  if (typeof value !== 'boolean') return invalid(`Invalid ${label}.`);
  return value;
}

function translations(value: unknown, allowDelete: boolean): CatalogTranslationPatch {
  const body = object(value);
  fields(body, [...TRANSLATION_LOCALES]);
  const result: CatalogTranslationPatch = {};
  for (const locale of TRANSLATION_LOCALES) {
    if (!Object.prototype.hasOwnProperty.call(body, locale)) continue;
    if (body[locale] === null && allowDelete) { result[locale] = null; continue; }
    const row = object(body[locale]);
    fields(row, ['name', 'description']);
    result[locale] = { name: text(row.name, 'localized name', 96), description: description(row.description) };
  }
  return result;
}

export function catalogCreate(value: unknown): CatalogCreate {
  const body = object(value);
  fields(body, ['sku', 'name', 'kind', 'price', 'currency', 'stackable', 'description', 'active', 'localized']);
  const sku = identifier(body.sku, 'SKU', 1, 64);
  if (body.kind !== 'theme' && body.kind !== 'skin' && body.kind !== 'effect' && body.kind !== 'item') return invalid('Invalid catalog kind.');
  if (body.currency !== 'coins' && body.currency !== 'gems') return invalid('Invalid currency.');
  const stackable = boolean(body.stackable, 'stackable flag');
  if ((body.kind === 'item') !== stackable) return invalid('Combat items must stack; cosmetic items must not stack.');
  return { sku, name: text(body.name, 'name', 96), kind: body.kind as CatalogCreate['kind'],
    price: integer(body.price, 'price', 1, 10000000), currency: body.currency,
    stackable, description: description(body.description), active: boolean(body.active, 'active flag'),
    ...('localized' in body ? { localized: translations(body.localized, false) as CatalogTranslations } : {}) };
}

export function catalogPatch(value: unknown): CatalogPatch {
  const body = object(value);
  fields(body, ['expectedVersion', 'name', 'price', 'description', 'active', 'localized']);
  const patch: CatalogPatch = { expectedVersion: integer(body.expectedVersion, 'expected version', 1, 2147483646) };
  if ('name' in body) patch.name = text(body.name, 'name', 96);
  if ('price' in body) patch.price = integer(body.price, 'price', 1, 10000000);
  if ('description' in body) patch.description = description(body.description);
  if ('active' in body) patch.active = boolean(body.active, 'active flag');
  if ('localized' in body) patch.localized = translations(body.localized, true);
  if (!Object.keys(patch).some((key) => key !== 'expectedVersion'
    && (key !== 'localized' || Object.keys(patch.localized ?? {}).length > 0))) return invalid('At least one catalog field must change.');
  return patch;
}

function queryInteger(value: unknown, fallback: number, min: number, max: number): number {
  if (value === undefined) return fallback;
  if (typeof value !== 'string' || !/^(0|[1-9][0-9]{0,5})$/.test(value)) return invalid('Invalid pagination.');
  return integer(Number(value), 'pagination', min, max);
}
export function pageInput(value: unknown, allowPlayer = false): Page & { playerId?: string } {
  const body = object(value);
  fields(body, allowPlayer ? ['limit', 'offset', 'playerId'] : ['limit', 'offset']);
  const page: Page & { playerId?: string } = {
    limit: queryInteger(body.limit, 25, 1, 100), offset: queryInteger(body.offset, 0, 0, 10000),
  };
  if ('playerId' in body) page.playerId = uuid(body.playerId);
  return page;
}
