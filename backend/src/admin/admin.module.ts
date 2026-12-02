import { Module } from '@nestjs/common';
import { EconomyModule } from '../economy.module';
import { RateGuard } from '../security';
import { AdminController } from './admin.controller';
import { AdminService } from './admin.service';
import { AdminGuard } from './security';

@Module({ imports: [EconomyModule], controllers: [AdminController], providers: [AdminService, AdminGuard, RateGuard] })
export class AdminModule {}
