//
//  IconViewController.m
//  Shellix
//
//  Created by Theodore Dubois on 12/13/19.
//

#import "AltIconViewController.h"

@interface AltIconViewController ()

@property (weak) IBOutlet UICollectionView *collectionView;

@property NSDictionary<NSString *, NSDictionary *> *altIcons;
@property NSArray<NSString *> *altIconNames;

@end

@interface AltIconCell : UICollectionViewCell

@property (weak, nonatomic) IBOutlet UIImageView *imageView;
@property (weak, nonatomic) IBOutlet UIImageView *checkboxImageView;
@property (weak, nonatomic) IBOutlet UILabel *nameLabel;

- (void)updateImage:(UIImage *)image name:(NSString *)name;

@end

@implementation AltIconViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    
    self.altIcons = [NSDictionary dictionaryWithContentsOfURL:
                     [NSBundle.mainBundle URLForResource:@"Icons"
                                           withExtension:@"plist"]];
    self.altIconNames = [self.altIcons.allKeys sortedArrayUsingSelector:@selector(compare:)];
    
    NSString *iconName = UIApplication.sharedApplication.alternateIconName;
    // it could also be one from an older version that doesn't exist anymore
    if (iconName == nil || self.altIcons[iconName] == nil)
        iconName = @"";
    NSIndexPath *indexPath = [NSIndexPath indexPathForItem:[self.altIconNames indexOfObject:iconName]
                                                inSection:0];
    [self.collectionView selectItemAtIndexPath:indexPath
                                      animated:NO
                                scrollPosition:UICollectionViewScrollPositionTop];
}

- (NSInteger)collectionView:(UICollectionView *)collectionView numberOfItemsInSection:(NSInteger)section {
    return self.altIconNames.count;
}

- (UICollectionViewCell *)collectionView:(UICollectionView *)collectionView cellForItemAtIndexPath:(NSIndexPath *)indexPath {
    AltIconCell *cell = [collectionView dequeueReusableCellWithReuseIdentifier:@"icon" forIndexPath:indexPath];
    NSString *iconName = self.altIconNames[indexPath.item];
    [cell updateImage:[UIImage imageNamed:iconName.length == 0 ? @"DefaultIcon" : iconName]
                 name:self.altIcons[iconName][@"description"]];
    return cell;
}

- (void)collectionView:(UICollectionView *)collectionView didSelectItemAtIndexPath:(NSIndexPath *)indexPath {
    NSString *iconName = self.altIconNames[indexPath.item];
    if (iconName.length == 0)
        iconName = nil;
    [UIApplication.sharedApplication setAlternateIconName:iconName completionHandler:^(NSError *err) {
        if (err != nil)
            NSLog(@"%@", err);
    }];
}

- (CGFloat)sideInset:(UICollectionViewFlowLayout *)layout {
    // For maximum aesthetics, there should be a decent amount of spacing between cells
    static const CGFloat kMinSpacer = 20;
    // The insets should be somewhat smaller than the spacer
    static const CGFloat kInsetToSpacerRatio = 0.75;
    
    CGFloat total = layout.collectionView.frame.size.width;
    CGFloat item = layout.itemSize.width;
    NSUInteger count = (int) (total / item);
    CGFloat spacer;
    CGFloat inset;
    do {
        CGFloat slack = total - (item * count);
        spacer = slack / (2 * kInsetToSpacerRatio + count - 1);
        inset = spacer * kInsetToSpacerRatio;
        count--;
    } while (spacer < kMinSpacer);
    return inset;
}
- (UIEdgeInsets)collectionView:(UICollectionView *)collectionView layout:(UICollectionViewFlowLayout *)layout insetForSectionAtIndex:(NSInteger)section {
    CGFloat sideInset = [self sideInset:layout];
    return UIEdgeInsetsMake(sideInset, sideInset, 20, sideInset);
}

@end

@implementation AltIconCell

- (void)awakeFromNib {
    [super awakeFromNib];
    
    CAShapeLayer *iconMask = [CAShapeLayer new];
    iconMask.frame = self.imageView.bounds;
    iconMask.path = [UIBezierPath bezierPathWithRoundedRect:self.imageView.bounds
                                               cornerRadius:self.imageView.bounds.size.width * 0.225].CGPath;
    self.imageView.layer.mask = iconMask;
    self.imageView.layer.minificationFilter = kCAFilterTrilinear;
    
    if (@available(iOS 13, *)) {
        self.checkboxImageView.image = UIImage.checkmarkImage;
    } else {
//        self.checkboxImageView.backgroundColor = UIColor.whiteColor;
//        self.checkboxImageView.layer.cornerRadius = self.checkboxImageView.bounds.size.width / 2;
    }

    self.isAccessibilityElement = YES;
}

- (void)updateImage:(UIImage *)image name:(NSString *)name {
    self.imageView.image = image;
    self.nameLabel.text = name;
    self.accessibilityLabel = name;
}

- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    self.checkboxImageView.hidden = !selected;
    self.accessibilityTraits = selected ? UIAccessibilityTraitSelected : 0;
}

@end
