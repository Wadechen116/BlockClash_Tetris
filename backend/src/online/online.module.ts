import { Module } from '@nestjs/common';
import { EconomyModule } from '../economy.module';
import { InternalGuard, RateGuard } from '../security';
import { OnlineController, OnlineEnabledGuard } from './online.controller';
import { OnlineService } from './online.service';

@Module({ imports: [EconomyModule], controllers: [OnlineController],
  providers: [OnlineService, InternalGuard, RateGuard, OnlineEnabledGuard], exports: [OnlineService] })
export class OnlineModule {}
