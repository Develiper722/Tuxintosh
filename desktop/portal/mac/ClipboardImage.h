// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
// Guard the decoded dimensions before constructing a bitmap. AppKit
// commonly supplies screenshots and images as TIFF instead of PNG.
static NSData *imageData(NSData *src,BOOL png) {
    if(!src.length || src.length>160u*1024u*1024u)return nil;
    CGImageSourceRef image=CGImageSourceCreateWithData((__bridge CFDataRef)src,NULL);
    if(!image)return nil;
    NSDictionary *props=CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(image,0,NULL));
    double w=[props[(__bridge NSString *)kCGImagePropertyPixelWidth] doubleValue];
    double h=[props[(__bridge NSString *)kCGImagePropertyPixelHeight] doubleValue];
    CFStringRef type=CGImageSourceGetType(image);
    BOOL direct=type && CFEqual(type,CFSTR("public.png"));
    CFRelease(image);
    if(!(w>0 && h>0 && w<=32768 && h<=32768 && w*h<=33554432))return nil;
    if(png && direct)return src;
    NSBitmapImageRep *rep=[NSBitmapImageRep imageRepWithData:src];
    return [rep representationUsingType:(png?NSBitmapImageFileTypePNG:NSBitmapImageFileTypeTIFF) properties:@{}];
}
