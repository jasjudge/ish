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
// 0 = Automatic, 1 = Always Light, 2 = Always Dark
@property NSInteger mode;

@end

// Each icon also exists as NAME-light and NAME-dark (made by app/Icons/variants.py),
// with the same look in light and dark mode. The default icon's copies are AppIcon-light and AppIcon-dark.
static NSArray<NSString *> *kModeSuffixes(void) {
    return @[@"", @"-light", @"-dark"];
}

static NSString *const kHeaderKind = @"header";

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
    
    NSString *iconName = UIApplication.sharedApplication.alternateIconName ?: @"";
    self.mode = 0;
    for (NSInteger mode = 1; mode < 3; mode++) {
        if ([iconName hasSuffix:kModeSuffixes()[mode]]) {
            self.mode = mode;
            iconName = [iconName substringToIndex:iconName.length - kModeSuffixes()[mode].length];
            break;
        }
    }
    if ([iconName isEqualToString:@"AppIcon"])
        iconName = @"";
    // it could also be one from an older version that doesn't exist anymore
    if (self.altIcons[iconName] == nil)
        iconName = @"";

    [self.collectionView registerClass:UICollectionReusableView.class
            forSupplementaryViewOfKind:UICollectionElementKindSectionHeader
                   withReuseIdentifier:kHeaderKind];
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
    [cell updateImage:[self previewForIcon:iconName] name:self.altIcons[iconName][@"description"]];
    return cell;
}

- (UIImage *)previewForIcon:(NSString *)iconName {
    UIImage *image = [UIImage imageNamed:iconName.length == 0 ? @"DefaultIcon" : [@"Icon " stringByAppendingString:iconName]];
    if (self.mode == 0)
        return image;
    UIUserInterfaceStyle style = self.mode == 1 ? UIUserInterfaceStyleLight : UIUserInterfaceStyleDark;
    return [image.imageAsset imageWithTraitCollection:[UITraitCollection traitCollectionWithUserInterfaceStyle:style]] ?: image;
}

- (UICollectionReusableView *)collectionView:(UICollectionView *)collectionView viewForSupplementaryElementOfKind:(NSString *)kind atIndexPath:(NSIndexPath *)indexPath {
    UICollectionReusableView *header = [collectionView dequeueReusableSupplementaryViewOfKind:kind withReuseIdentifier:kHeaderKind forIndexPath:indexPath];
    UISegmentedControl *control = [header viewWithTag:1];
    if (control == nil) {
        control = [[UISegmentedControl alloc] initWithItems:@[@"Automatic", @"Always Light", @"Always Dark"]];
        control.tag = 1;
        control.accessibilityLabel = @"Icon appearance";
        control.translatesAutoresizingMaskIntoConstraints = NO;
        [control addTarget:self action:@selector(modeChanged:) forControlEvents:UIControlEventValueChanged];
        [header addSubview:control];
        [NSLayoutConstraint activateConstraints:@[
            [control.centerXAnchor constraintEqualToAnchor:header.centerXAnchor],
            [control.bottomAnchor constraintEqualToAnchor:header.bottomAnchor],
            [control.leadingAnchor constraintGreaterThanOrEqualToAnchor:header.layoutMarginsGuide.leadingAnchor],
            [control.trailingAnchor constraintLessThanOrEqualToAnchor:header.layoutMarginsGuide.trailingAnchor],
        ]];
    }
    control.selectedSegmentIndex = self.mode;
    return header;
}

- (CGSize)collectionView:(UICollectionView *)collectionView layout:(UICollectionViewLayout *)layout referenceSizeForHeaderInSection:(NSInteger)section {
    return CGSizeMake(collectionView.bounds.size.width, 48);
}

- (NSString *)selectedIconName {
    NSIndexPath *selected = self.collectionView.indexPathsForSelectedItems.firstObject;
    return selected ? self.altIconNames[selected.item] : @"";
}

- (void)applyIcon:(NSString *)iconName {
    NSString *name = nil;
    if (self.mode != 0)
        name = [(iconName.length == 0 ? @"AppIcon" : iconName) stringByAppendingString:kModeSuffixes()[self.mode]];
    else if (iconName.length != 0)
        name = iconName;
    NSString *current = UIApplication.sharedApplication.alternateIconName;
    if (name == current || [name isEqualToString:current])
        return;
    [UIApplication.sharedApplication setAlternateIconName:name completionHandler:^(NSError *err) {
        if (err != nil)
            NSLog(@"%@", err);
    }];
}

- (void)modeChanged:(UISegmentedControl *)control {
    NSString *iconName = [self selectedIconName];
    self.mode = control.selectedSegmentIndex;
    // Show the previews in the chosen appearance, and keep the selection
    for (NSIndexPath *indexPath in self.collectionView.indexPathsForVisibleItems) {
        AltIconCell *cell = (AltIconCell *)[self.collectionView cellForItemAtIndexPath:indexPath];
        NSString *name = self.altIconNames[indexPath.item];
        [cell updateImage:[self previewForIcon:name] name:self.altIcons[name][@"description"]];
    }
    [self applyIcon:iconName];
}

- (void)collectionView:(UICollectionView *)collectionView didSelectItemAtIndexPath:(NSIndexPath *)indexPath {
    [self applyIcon:self.altIconNames[indexPath.item]];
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
