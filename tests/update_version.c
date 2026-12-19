#include "update_version.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    assert(update_release_is_current("{\"tag_name\":\"build-55\",\"body\":\"01.33: release\"}","01.33"));
    assert(update_release_is_current("{\"body\": \"01.32: old\"}","01.33"));
    assert(!update_release_is_current("{\"body\":\"01.34: new\"}","01.33"));
    assert(!update_release_is_current("{\"body\":\"01.33-beta\"}","01.33"));
    assert(!update_release_is_current("{\"tag_name\":\"build-55\"}","01.33"));
    puts("PASS: release version skips current, accepts newer and unknown notes");
}
