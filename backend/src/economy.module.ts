import { Module } from '@nestjs/common';
import { AuthService } from './auth.service';
import { Database } from './database';
import { EconomyService } from './economy.service';
import { EconomyController, HealthController, InternalController } from './controllers';
import { InternalGuard, PlayerGuard, RateGuard } from './security';
import { P2pController, P2pInternalController } from './p2p/p2p.controller';
import { P2pService } from './p2p/p2p.service';

@Module({
  controllers: [EconomyController, InternalController, HealthController, P2pController, P2pInternalController],
  providers: [Database, AuthService, EconomyService, PlayerGuard, InternalGuard, RateGuard, P2pService],
  exports: [Database, AuthService, EconomyService, P2pService],
})
export class EconomyModule {}
