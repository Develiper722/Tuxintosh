// SPDX-License-Identifier: GPL-3.0-or-later
// Application titles and Mac leaf names are already known to Catalog. Keep
// immutable references for typeahead, separate from the Core Spotlight
// writer queue. No document contents or prior searches are cached here.
static NSArray *quickApps, *quickFiles;
static NSDictionary *quickAliases;
static void publishNames(NSDictionary *paths,NSDictionary *aliases){
    NSMutableArray *apps=[NSMutableArray array], *files=[NSMutableArray array];
    for(NSString *p in paths)@autoreleasepool {
        BOOL app=([paths[p] unsignedLongLongValue]&7)==Application;
        NSMutableArray *dest=app?apps:files;
        [dest addObject:p];
        [dest addObject:p.lastPathComponent];
    }
    @synchronized(Catalog.class){
        quickApps=apps.copy;quickFiles=files.copy;quickAliases=aliases.copy;
    }
}
// Avoid waiting on a cold Core Spotlight connection to launch an app.
// Bootstrap only the immediate children of the three application roots.
// Subsequent updates come from the catalog's normal incremental watches.
void PrimeApplications(void){
    NSMutableDictionary *paths=[NSMutableDictionary dictionary];
    for(NSUInteger i=0;i<3;i++){
        NSString *base=roots()[i];
        int fd=open(base.fileSystemRepresentation,dirFlags);
        if(fd<0)continue;
        DIR *d=!blocked(fd)?fdopendir(fd):NULL;
        if(!d){close(fd);continue;}
        struct dirent *entry;
        while(paths.count<4096 && (entry=readdir(d)))@autoreleasepool {
            NSString *n=[NSString stringWithUTF8String:entry->d_name];
            if(!excluded(n)&&[n.pathExtension.lowercaseString isEqual:@"app"]){
                NSString *p=[base stringByAppendingPathComponent:n];
                if([Catalog canOpen:p])paths[p]=@(Application);
            }
        }
        closedir(d);
    }
    publishNames(paths,@{});
}
NSArray *LocalNames(NSString *term,BOOL aliases,NSUInteger limit){
    NSArray *apps,*files;
    NSDictionary *terms;
    @synchronized(Catalog.class){apps=quickApps;files=quickFiles;terms=quickAliases;}
    if(!apps || !term.length || !limit)return @[];
    NSMutableArray *ranks[5];
    for(int i=0;i<5;i++)ranks[i]=[NSMutableArray array];
    NSStringCompareOptions opts=NSCaseInsensitiveSearch|NSDiacriticInsensitiveSearch;
    uint64_t deadline=now()+32;
    for(NSArray *list in @[apps,files]){
        for(NSUInteger i=0;i+1<list.count;i+=2)@autoreleasepool{
            if(!(i&127)&&now()>=deadline)break;
            NSString *p=list[i],*n=list[i+1];
            NSRange found=[n rangeOfString:term options:opts];
            int r;
            if(found.location==NSNotFound){
                NSString *words=terms[p];
                if(!aliases||!words.length||[words rangeOfString:term options:opts].location==NSNotFound)continue;
                r=4;
            }else if(!found.location){
                BOOL exact=found.length==n.length||(list==apps && n.length==found.length+4);
                r=exact?0:(list==apps?1:2);
            }else r=3;
            if(ranks[r].count<limit)[ranks[r] addObject:p];
        }
    }
    NSMutableArray *hits=[NSMutableArray array];
    for(int i=0;i<5;i++){
        [ranks[i] sortUsingSelector:@selector(localizedStandardCompare:)];
        for(NSString *p in ranks[i]){
            if(hits.count>=limit)return hits;
            if([Catalog canOpen:p])[hits addObject:p];
        }
    }
    return hits;
}
