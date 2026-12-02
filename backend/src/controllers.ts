import { Body, Controller, Get, HttpCode, Inject, Post, Req, UseGuards } from '@nestjs/common';
import { AuthService } from './auth.service';
import { Database, SCHEMA_VERSION } from './database';
import { EconomyService } from './economy.service';
import { ApiError } from './errors';
import { bearer, InternalGuard, PlayerGuard, PlayerRequest, RateGuard } from './security';
import { equipInput, fields, identifier, object, playerName, purchaseInput, resultsInput, uuid } from './validation';

@Controller('v1')
@UseGuards(RateGuard)
export class EconomyController {
  constructor(@Inject(AuthService) private readonly auth: AuthService,
    @Inject(EconomyService) private readonly economy: EconomyService) {}

  @Post('auth/guest')
  async guest(@Body() value: unknown) {
    const body = object(value);
    fields(body, ['name']);
    return this.auth.createGuest(playerName(body.name));
  }

  @Post('auth/logout')
  @HttpCode(204)
  @UseGuards(PlayerGuard)
  async logout(@Req() request: PlayerRequest): Promise<void> { await this.auth.revoke(bearer(request.headers.authorization)); }

  @Get('profile')
  @UseGuards(PlayerGuard)
  profile(@Req() request: PlayerRequest) { return { profile: request.player }; }

  @Get('catalog')
  catalog() { return this.economy.catalog(); }

  @Post('purchases')
  @HttpCode(200)
  @UseGuards(PlayerGuard)
  purchase(@Req() request: PlayerRequest, @Body() value: unknown) { return this.economy.purchase(request.player.id, purchaseInput(value)); }

  @Post('equip')
  @HttpCode(200)
  @UseGuards(PlayerGuard)
  async equip(@Req() request: PlayerRequest, @Body() value: unknown) { return { profile: await this.economy.equip(request.player.id, equipInput(value)) }; }
}

@Controller('internal/v1')
@UseGuards(RateGuard, InternalGuard)
export class InternalController {
  constructor(@Inject(EconomyService) private readonly economy: EconomyService) {}

  @Post('items/consume')
  @HttpCode(200)
  consume(@Body() value: unknown) {
    const body = object(value);
    fields(body, ['playerId', 'sku', 'useId', 'matchId', 'targetId', 'rulesVersion']);
    return this.economy.consumeItem(uuid(body.playerId), identifier(body.sku, 'SKU', 1, 64), identifier(body.useId, 'use ID', 8, 128), {
      matchId: identifier(body.matchId, 'match ID', 8, 128), targetId: uuid(body.targetId),
      rulesVersion: identifier(body.rulesVersion, 'rules version', 1, 64),
    });
  }

  @Post('matches/settle')
  @HttpCode(200)
  settle(@Body() value: unknown) {
    const body = object(value);
    fields(body, ['matchId', 'results']);
    return this.economy.settleMatch(identifier(body.matchId, 'match ID', 8, 128), resultsInput(body.results));
  }
}

@Controller()
export class HealthController {
  constructor(@Inject(Database) private readonly database: Database) {}
  @Get('healthz')
  async health() {
    try {
      const result = await this.database.query('SELECT max(version) AS version FROM schema_migrations');
      if (result.rows[0]?.version !== SCHEMA_VERSION) throw new Error('schema');
      return { status: 'ok', database: 'ready', schemaVersion: SCHEMA_VERSION };
    } catch { throw new ApiError('not_ready', 'Database is unavailable or requires migration.', 503); }
  }
}
