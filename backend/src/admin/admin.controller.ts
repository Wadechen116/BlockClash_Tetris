import { Body, Controller, Get, HttpCode, Inject, Param, Patch, Post, Query, Req, UseGuards } from '@nestjs/common';
import { RateGuard } from '../security';
import { AdminService } from './admin.service';
import { AdminGuard, AdminRequest } from './security';

@Controller('admin/v1')
@UseGuards(RateGuard, AdminGuard)
export class AdminController {
  constructor(@Inject(AdminService) private readonly admin: AdminService) {}

  @Get('catalog')
  catalog() { return this.admin.catalog(); }

  @Post('catalog')
  create(@Body() body: unknown, @Req() request: AdminRequest) { return this.admin.create(body, request.adminActor); }

  @Patch('catalog/:sku')
  @HttpCode(200)
  update(@Param('sku') sku: string, @Body() body: unknown, @Req() request: AdminRequest) {
    return this.admin.update(sku, body, request.adminActor);
  }

  @Get('orders')
  orders(@Query() query: unknown) { return this.admin.orders(query); }

  @Get('players/:id/profile')
  profile(@Param('id') id: string) { return this.admin.profile(id); }

  @Get('audit')
  audit(@Query() query: unknown) { return this.admin.auditLog(query); }
}
