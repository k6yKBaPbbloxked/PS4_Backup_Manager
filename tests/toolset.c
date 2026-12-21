#include "toolset.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <orbis/Pad.h>

int main(int argc,char **argv){
    assert(argc==2);
    ts_scan(argv[1]);
    assert(!ts.error && ts.page==TS_LIST && ts.count==3);
    assert(!strcmp(ts.dates[0],"20280229") && !strcmp(ts.dates[1],"20260313"));
    ts_key(ORBIS_PAD_BUTTON_CROSS);
    assert(ts.page==TS_LOADING);
    ts_preview();
    TsFile *app=&ts.db[TS_APPS],*dlc=&ts.db[TS_ADDONS],*av=&ts.db[TS_MEDIA];
    assert(ts.page==TS_SUMMARY && app->count==1 && dlc->count==10);
    assert(!strcmp(app->rows[0].title,"Игра") && !strcmp(app->rows[0].detail,"/user/app/DEMO"));
    assert(!strcmp(dlc->rows[0].id,dlc->rows[1].id));
    assert(strcmp(dlc->rows[0].content,dlc->rows[1].content));
    assert(strlen(app->digest)==64 && !av->error[0] && av->count==0);
    ts_key(ORBIS_PAD_BUTTON_DOWN);
    ts_key(ORBIS_PAD_BUTTON_CROSS);
    assert(ts.page==TS_CONTENT);
    ts_key(ORBIS_PAD_BUTTON_RIGHT);
    assert(ts.row==8);
    ts_key(ORBIS_PAD_BUTTON_CIRCLE);
    ts_key(ORBIS_PAD_BUTTON_DOWN);
    ts_key(ORBIS_PAD_BUTTON_CROSS);
    assert(ts.page==TS_SUMMARY);
    ts_key(ORBIS_PAD_BUTTON_CIRCLE);
    ts_key(ORBIS_PAD_BUTTON_DOWN);
    ts_preview();
    assert(app->error[0] && app->count==0 && dlc->count==10 && av->error[0]);
    ts_key(ORBIS_PAD_BUTTON_CIRCLE);
    ts_key(ORBIS_PAD_BUTTON_DOWN);
    ts_preview();
    assert(app->error[0] && dlc->error[0] && av->error[0]);
    ts_key(ORBIS_PAD_BUTTON_TRIANGLE);
    assert(ts.page==TS_LIST && !ts.db[0].count && ts.selected==0);
    ts_key(ORBIS_PAD_BUTTON_CIRCLE);
    assert(ts.page==TS_CLOSED);
    ts_scan("/no-such-toolset-test-root");
    assert(ts.error && ts.count==0);
    puts("PASS: Toolset date order, read-only catalogs, distinct themes, invalid/partial sets, navigation");
}
